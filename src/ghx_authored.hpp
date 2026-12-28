#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace gh {
using AuthoredNoteSink = std::function<void(std::uint32_t, std::string_view)>;
}

#if defined(GH_ENABLE_GHX) || defined(GH_GHX_PORTABLE_READER)
#include "ghx/reader.hpp"
#include "sha256.hpp"
#include "../third_party/ghx/src/limits.hpp"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#ifdef GH_ENABLE_GHX
#include "ghx/writer.hpp"
#include "ghx_pages.hpp"
#include <cstdlib>
#include <utility>
#include <vector>
#else
#include "miniz.h"
#endif

namespace gh::authored {
using View = std::string_view;
using U = std::uint64_t;
inline void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

inline void little(std::string& out, U value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out.push_back(char((value >> (8 * i)) & 255));
}

inline void hashNote(Sha256& hash, std::uint32_t section, View note) {
    std::uint8_t header[8];
    for (unsigned i = 0; i < 4; ++i) {
        header[i] = std::uint8_t(section >> (8 * i));
        header[i + 4] = std::uint8_t(note.size() >> (8 * i));
    }
    hash.update(header, sizeof header);
    hash.update(note.data(), note.size());
}

#ifdef GH_ENABLE_GHX
inline ghx::WriterOptions optionsFor(const GhxPageOptions& admission, bool small) {
    ghx::WriterOptions options;
    options.indexed = true;
    options.max_notes = admission.maxNotes;
    // Blocks encoded on up to four threads (the same bytes on any number).
    options.workers = std::max(admission.workers, std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
    if (small) {
        // Avoid page and directory overhead on small charts.
        options.compressed_manifest = true;
        options.profile = ghx::CompressionProfile::maximum;
    } else {
        options.page_rows = 32;
        options.compact_blocks = true;
        // GHX's automatic profile (standalone a027d54, its own default):
        // smaller than balanced and maximum on paged charts, and several
        // times faster to write.
        options.profile = ghx::CompressionProfile::automatic;
    }
    if (const char* value = std::getenv("GHX_COMPRESSION")) {
        const View profile(value);
        if (profile == "fast") options.profile = ghx::CompressionProfile::fast;
        else if (profile == "balanced") options.profile = ghx::CompressionProfile::balanced;
        else if (profile == "max") options.profile = ghx::CompressionProfile::maximum;
        else if (profile == "absolute") options.profile = ghx::CompressionProfile::absolute;
        else if (profile == "automatic") options.profile = ghx::CompressionProfile::automatic;
        else throw std::runtime_error("GHX_COMPRESSION must be fast, balanced, max, absolute or automatic");
    }
    return options;
}
// Small charts are written twice, with maximum and with automatic, and the
// smaller file kept: each wins on some (automatic's preset-dictionary
// manifest on the smallest, maximum's records on others). GHX_COMPRESSION,
// when set, is the one profile used.
inline bool tryBothProfiles(bool small) { return small && !std::getenv("GHX_COMPRESSION"); }
#else
// Portable builds already ship miniz and SHA-256. Emit standard GHX1
// revision 1 blocks (stored or DEFLATE) with one physical row per note.
class PortableWriter {
    std::ostream& out_;
    std::string raw_, offsets_;
    std::uint32_t rows_ = 0;
    U total_ = 0, position_ = 0;

    static std::string digest(View bytes) {
        Sha256 hash;
        hash.update(bytes.data(), bytes.size());
        const auto result = hash.finish();
        return std::string(reinterpret_cast<const char*>(result.data()), result.size());
    }

    static std::string deflateBytes(View bytes) {
        mz_ulong n = mz_compressBound(mz_ulong(bytes.size()));
        std::string packed(n, '\0');
        check(mz_compress2(reinterpret_cast<unsigned char*>(packed.data()), &n,
                           reinterpret_cast<const unsigned char*>(bytes.data()), mz_ulong(bytes.size()), 9) == MZ_OK,
              "GHX DEFLATE failed");
        packed.resize(n);
        return packed;
    }

    void write(View bytes) {
        out_.write(bytes.data(), std::streamsize(bytes.size()));
        check(bool(out_), "GHX write failed");
        position_ += bytes.size();
    }

    void flush() {
        if (!rows_) return;
        if (!offsets_.empty()) offsets_ += ',';
        offsets_ += std::to_string(position_);
        auto packed = deflateBytes(raw_);
        const bool smaller = packed.size() < raw_.size();
        const auto& payload = smaller ? packed : raw_;
        std::string header = "BLK1";
        little(header, smaller ? 1 : 0, 4);
        little(header, rows_, 4);
        little(header, raw_.size(), 4);
        little(header, payload.size(), 4);
        write(header);
        write(digest(raw_));
        write(payload);
        raw_.clear();
        rows_ = 0;
    }

public:
    explicit PortableWriter(std::ostream& out) : out_(out) {
        write(View("GHX1\1\0\0\0", 8));
    }
    void append(std::uint32_t section, View note) {
        if (raw_.size() + 8 + note.size() > (1u << 20)) flush();
        little(raw_, section, 4);
        little(raw_, note.size(), 4);
        raw_.append(note);
        ++rows_;
        ++total_;
    }
    U finish(const std::string& chart) {
        flush();
        std::string meta = "{\"chart\":" + chart + ",\"blocks\":[" + offsets_ + "],\"notes\":" + std::to_string(total_) + "}";
        check(meta.size() <= ghx::limits::manifest_bytes(), "GHX manifest budget exceeded");
        std::string footer = "GHXE";
        if (meta.size() <= (64u << 20)) {
            std::string packed;
            little(packed, meta.size(), 4);
            packed += deflateBytes(meta);
            if (packed.size() < meta.size()) {
                meta.swap(packed);
                footer = "GHXZ";
            }
        }
        little(footer, position_, 8);
        little(footer, meta.size(), 8);
        write(meta);
        write(footer);
        write(digest(meta));
        return total_;
    }
};
#endif

// The caller owns a fresh private staging path. Leave publication to the
// editor transaction, including any external events and legacy backups.
template<class Generate>
void save(const std::filesystem::path& staged, U expected, Generate generate) {
#ifdef GH_ENABLE_GHX
    const auto admission = ghxDesktopAdmission();
    const auto limit = admission.maxNotes;
#else
    const auto limit = ghx::default_note_budget;
#endif
    check(expected && expected <= limit, "GHX note count outside the gameplay budget");
    check(!std::filesystem::exists(std::filesystem::symlink_status(staged)), "GHX staging path occupied");
    Sha256 before, after;
    std::string chart;
#ifdef GH_ENABLE_GHX
    if (tryBothProfiles(expected <= 32768)) {
        // The rows kept (at most 32768), each profile written from them.
        std::vector<std::pair<std::uint32_t, std::string>> kept;
        kept.reserve(std::size_t(expected));
        const AuthoredNoteSink keep = [&](std::uint32_t section, View note) {
            check(kept.size() < expected && !note.empty() && note.size() <= (1u << 20), "invalid authored GHX row");
            hashNote(before, section, note);
            kept.emplace_back(section, std::string(note));
        };
        chart = generate(keep);
        check(kept.size() == expected, "GHX authored note count changed");
        const auto write = [&](const std::filesystem::path& path, ghx::CompressionProfile profile) {
            std::ofstream out(path, std::ios::binary);
            check(bool(out), "could not create GHX");
            auto options = optionsFor(admission, true);
            options.profile = profile;
            ghx::Writer writer(out, options);
            for (const auto& row : kept) writer.append(row.first, row.second);
            check(writer.finish(chart) == expected, "GHX authored note count changed");
            out.close();
            check(bool(out), "could not close GHX");
        };
        auto other = staged;
        other += ".automatic";
        check(!std::filesystem::exists(std::filesystem::symlink_status(other)), "GHX staging path occupied");
        struct Remove {
            const std::filesystem::path& p;
            ~Remove() { std::error_code ec; std::filesystem::remove(p, ec); }
        } removeOther{other};
        write(staged, ghx::CompressionProfile::maximum);
        write(other, ghx::CompressionProfile::automatic);
        if (std::filesystem::file_size(other) < std::filesystem::file_size(staged)) {
            std::filesystem::remove(staged);
            std::filesystem::rename(other, staged);
        }
    } else
#endif
    {
        std::ofstream out(staged, std::ios::binary);
        check(bool(out), "could not create GHX");
#ifdef GH_ENABLE_GHX
        ghx::Writer writer(out, optionsFor(admission, expected <= 32768));
#else
        PortableWriter writer(out);
#endif
        U rows = 0;
        const AuthoredNoteSink emit = [&](std::uint32_t section, View note) {
            check(rows < expected && !note.empty() && note.size() <= (1u << 20), "invalid authored GHX row");
            hashNote(before, section, note);
            writer.append(section, note);
            ++rows;
        };
        chart = generate(emit);
        check(rows == expected && writer.finish(chart) == expected, "GHX authored note count changed");
        out.close();
        check(bool(out), "could not close GHX");
    }
    ghx::Reader reader(staged);
    check(reader.chart_json() == chart, "GHX chart metadata changed");
    const auto count = reader.visit_all([&](const ghx::NoteRecord& r) {
        hashNote(after, r.section, r.json);
    }, expected);
    check(count == expected && before.finish() == after.finish(), "GHX ordered note verification failed");
}
}  // namespace gh::authored
#endif
