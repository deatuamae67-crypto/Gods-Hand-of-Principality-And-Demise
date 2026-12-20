#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// One editor save can change a JSON, a binary chart and a separate event
// file. Stage beside each destination and retain every previous version.
// A failed operation rolls back. An interrupted process leaves a lock and
// recovery map for manual inspection. Never replay paths from a mod.
namespace gh::editor_files {
namespace fs = std::filesystem;

class Save {
    using Check = std::function<void(const fs::path&)>; // empty path means absent
    struct File {
        Check check;
        fs::path target, directory, staged, previous;
        bool moved = false, installed = false, recovery = false;
    };
    std::vector<File> files_;
    bool finished_ = false;
    std::vector<fs::path> locks_;
    bool recovery_ = false;

    void lockDirectories() {
        for (const auto& file : files_) {
            auto dir = file.target.parent_path() / ".gh-save-lock";
            bool held = false;
            for (const auto& lock : locks_)
                if (fs::equivalent(lock.parent_path(), dir.parent_path())) held = true;
            if (held) continue;
            if (!fs::create_directory(dir))
                throw std::runtime_error("Another or interrupted save. Check .gh-save-lock before retrying.");
            locks_.push_back(std::move(dir));
        }
    }

    void recoveryMap() const {
        for (const auto& dir : locks_) {
            std::ofstream out(dir / "recovery.txt", std::ios::binary);
            out << "Inspect all destinations before removing the lock. Paths are relative to the song folder.\n"
                   "Destination, previous version, staged version (empty means absent)\n";
            auto name = [](const fs::path& p) {
                auto u = p.generic_u8string();
                return std::string(u.begin(), u.end());
            };
            for (const auto& f : files_) {
                if (!fs::equivalent(dir.parent_path(), f.target.parent_path())) continue;
                auto staged = f.directory.filename() / f.staged.filename();
                out << std::quoted(name(f.target.filename())) << ' ' << std::quoted(name(f.previous.filename()))
                    << ' ' << std::quoted(name(staged)) << '\n';
            }
            out.close();
            if (!out) throw std::runtime_error("could not write editor recovery map");
        }
    }

    // Publish without replacing a file that arrived since the check.
    // On filesystems without links, copy_file also defaults to no replacement.
    static void install(const fs::path& src, const fs::path& dst) {
        std::error_code ec;
        fs::create_hard_link(src, dst, ec);
        if (ec) fs::copy_file(src, dst);
    }

    void unlock() {
        if (recovery_) return;
        for (const auto& dir : locks_) {
            std::error_code ec;
            fs::remove(dir / "recovery.txt", ec);
            fs::remove(dir, ec);
        }
        locks_.clear();
    }

    File& add(const fs::path& target) {
        if (finished_) throw std::logic_error("save already finished");
        for (const auto& file : files_)
            if (file.target == fs::absolute(target)) throw std::runtime_error("duplicate save destination");
        files_.emplace_back();
        files_.back().target = fs::absolute(target);
        return files_.back();
    }

    // Replacements and displaced charts each get a fresh backup.
    // Dangling symlinks occupy names too.
    static fs::path previousPath(const File& file) {
        auto type = fs::symlink_status(file.target).type();
        if (type == fs::file_type::not_found && !file.staged.empty()) return {};
        if (type != fs::file_type::regular)
            throw std::runtime_error("expected a regular chart or event file");
        for (std::uint64_t k = 1; k != 0; ++k) {
            fs::path backup = file.target;
            backup += k == 1 ? ".bak" : ".bak" + std::to_string(k);
            if (fs::symlink_status(backup).type() == fs::file_type::not_found) return backup;
        }
        throw std::runtime_error("no backup name available");
    }

    void rollback() {
        const fs::path* recovery = nullptr;
        for (auto it = files_.rbegin(); it != files_.rend(); ++it) {
            std::error_code ec;
            if (it->installed) {
                if (it->check) {
                    if (fs::equivalent(it->target, it->staged, ec)) fs::remove(it->target, ec);
                    else if (!ec) ec = std::make_error_code(std::errc::file_exists);
                } else fs::rename(it->target, it->staged, ec);
            }
            if (!ec && it->moved) {
                if (fs::symlink_status(it->target, ec).type() == fs::file_type::not_found)
                    fs::rename(it->previous, it->target, ec);
                else if (!ec) ec = std::make_error_code(std::errc::file_exists);
            }
            if (ec) {
                recovery_ = it->recovery = true;  // never delete the last copy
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
        unlock();
        for (const auto& file : files_) {
            if (file.recovery || file.directory.empty()) continue;
            std::error_code ec;
            fs::remove_all(file.directory, ec);
        }
    }

    fs::path stage(const fs::path& target, Check check = {}) {
        auto& file = add(target);
        file.check = std::move(check);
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
        lockDirectories();
        for (auto& file : files_) {
            file.previous = previousPath(file);
            if (file.check) file.check(file.previous.empty() ? fs::path{} : file.target);
        }
        recoveryMap();
        try {
            for (auto& file : files_) {
                if (file.previous.empty()) continue;
                fs::rename(file.target, file.previous);
                file.moved = true;
                if (file.check) file.check(file.previous);
            }
            for (auto& file : files_) {
                if (file.staged.empty()) continue;
                if (file.check) install(file.staged, file.target);
                else fs::rename(file.staged, file.target);
                file.installed = true;
            }
            unlock();
        } catch (...) {
            rollback();
            throw;
        }
    }
};
}  // namespace gh::editor_files
