#pragma once

#include <cstdint>
#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// One editor save can change a JSON, a binary chart and a separate event
// file. Stage beside each destination so publication only needs renames.
// Rollback handles filesystem errors during a save, not process crashes.
namespace gh::editor_files {
namespace fs = std::filesystem;

class Save {
    struct File {
        fs::path target, directory, staged, previous;
        bool moved = false, installed = false, recovery = false;
    };
    std::vector<File> files_;
    bool finished_ = false;

    File& add(const fs::path& target) {
        if (finished_) throw std::logic_error("save already finished");
        for (const auto& file : files_)
            if (file.target == target) throw std::runtime_error("duplicate save destination");
        files_.emplace_back();
        files_.back().target = target;
        return files_.back();
    }

    // A replacement keeps the first version as .bak. A displaced chart
    // always gets its own backup. Dangling symlinks occupy names too.
    static fs::path previousPath(const File& file) {
        auto type = fs::symlink_status(file.target).type();
        if (type == fs::file_type::not_found && !file.staged.empty()) return {};
        if (type != fs::file_type::regular)
            throw std::runtime_error("expected a regular chart or event file");
        for (std::uint64_t k = 1; k != 0; ++k) {
            fs::path backup = file.target;
            backup += k == 1 ? ".bak" : ".bak" + std::to_string(k);
            if (fs::symlink_status(backup).type() == fs::file_type::not_found) return backup;
            if (!file.staged.empty()) return file.directory / "previous";
        }
        throw std::runtime_error("no backup name available");
    }

    void rollback() {
        const fs::path* recovery = nullptr;
        for (auto it = files_.rbegin(); it != files_.rend(); ++it) {
            std::error_code ec;
            if (it->installed) fs::rename(it->target, it->staged, ec);
            if (!ec && it->moved) fs::rename(it->previous, it->target, ec);
            if (ec) {
                it->recovery = true;  // never delete the last copy
                recovery = it->moved ? &it->previous : &it->target;
            }
        }
        if (recovery)
            throw fs::filesystem_error("save rollback incomplete, check", *recovery, std::make_error_code(std::errc::io_error));
    }

public:
    Save() = default;
    Save(const Save&) = delete;
    Save& operator=(const Save&) = delete;
    ~Save() {
        for (const auto& file : files_) {
            if (file.recovery || file.directory.empty()) continue;
            std::error_code ec;
            fs::remove_all(file.directory, ec);
        }
    }

    fs::path stage(const fs::path& target) {
        auto& file = add(target);
        std::random_device random;
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            auto dir = target.parent_path() / (".gh-save-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (!fs::create_directory(dir)) continue;
            file.directory = std::move(dir);
            file.staged = (file.directory / "next").replace_extension(target.extension());
            return file.staged;
        }
        throw std::runtime_error("could not create editor save directory");
    }

    void displace(const fs::path& target) { add(target); }

    void commit() {
        if (finished_) throw std::logic_error("save already finished");
        finished_ = true;
        for (auto& file : files_) file.previous = previousPath(file);
        try {
            for (auto& file : files_) {
                if (file.previous.empty()) continue;
                fs::rename(file.target, file.previous);
                file.moved = true;
            }
            for (auto& file : files_) {
                if (file.staged.empty()) continue;
                fs::rename(file.staged, file.target);
                file.installed = true;
            }
        } catch (...) {
            rollback();
            throw;
        }
    }
};
}  // namespace gh::editor_files
