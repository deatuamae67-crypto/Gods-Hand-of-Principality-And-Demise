// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Installs mods dropped into mods/ as .zip files (a .7z becomes one first):
// each is moved to mods/.installed/ and read there (2.9.1: nothing unpacked;
// a single top-level folder is kept as the mod name), its mod mounted at
// mods/<mod>/ (vfs.hpp). Entries that would leave the folder are skipped.
// What each zip holds is recorded (mod_sync.hpp): a newer copy of the same
// zip stands for the files it no longer has, and that change can be removed
// again on the MOD PACKS screen.
#pragma once

#include <functional>
#include <string>

namespace gh {

// Called with the archive name and how far along it is (0..1).
using InstallProgress = std::function<void(const std::string& zip, double fraction)>;

int installModZips(const std::string& modsDir, std::string& report, const InstallProgress& progress = {});

}  // namespace gh
