// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "mod_install.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#include "common.hpp"
#include "mod_sync.hpp"
#include "sevenzip.hpp"

namespace gh {

namespace fs = std::filesystem;

namespace {
fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
}  // namespace

int installModZips(const std::string& modsDirS, std::string& report, const InstallProgress& progress) {
    const fs::path modsDir = toPath(modsDirS);
    std::error_code ec;
    if (!fs::is_directory(modsDir, ec)) return 0;
    std::vector<fs::path> zips, sevens;
    for (fs::directory_iterator it(modsDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        const std::string n = pathStr(it->path().filename());
        if (endsWithI(n, ".zip")) zips.push_back(it->path());
        else if (endsWithI(n, ".7z")) sevens.push_back(it->path());
    }
    const fs::path done = modsDir / ".installed";
    // A .7z becomes a .zip of the same files first (sevenzip.hpp), then
    // installs as one; the .7z itself goes to .installed/ with it.
    for (const fs::path& s : sevens) {
        const std::string name = pathStr(s.filename());
        fs::path zip = s;
        zip.replace_extension(".zip");
        if (std::find(zips.begin(), zips.end(), zip) != zips.end()) zip = modsDir / toPath(pathStr(s.stem()) + " (7z).zip");
        if (progress) progress(name, 0.0);
        std::string err;
        if (!sevenZipToZip(pathStr(s), pathStr(zip), err, [&](double f) { if (progress) progress(name, f); })) {
            report += name + ": failed, " + err + "\n";
            continue;
        }
        fs::create_directories(done, ec);
        fs::rename(s, done / s.filename(), ec);
        if (ec) fs::remove(s, ec);
        zips.push_back(zip);
    }
    int installed = 0;
    for (const fs::path& z : zips) {
        const std::string name = pathStr(z.filename());
        if (progress) progress(name, 0.0);
        // Recorded file by file: a newer copy of the same zip later removes
        // what it no longer has, and the change can be taken back (mod_sync.hpp).
        // 2.9.1: read inside the zip, kept in .installed/ (moved there), nothing unpacked.
        modsync::InstallResult res;
        modsync::InstallOptions opt;
        opt.inPlace = true;
        const bool ok = modsync::installZips(modsDirS, {pathStr(z)}, opt, res,
                                             [&](const std::string&, double f) { if (progress) progress(name, f); });
        report += name + ": " + (ok ? "installed, " : "failed, ") + res.message + "\n";
        if (!ok) continue;
        ++installed;
        if (fs::exists(z, ec)) {  // not moved (a zip of the same mod twice): kept with the others, as before
            fs::create_directories(done, ec);
            fs::rename(z, done / z.filename(), ec);
            if (ec) fs::remove(z, ec);
        }
    }
    return installed;
}

}  // namespace gh
