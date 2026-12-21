// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#pragma once

#include <functional>
#include <string>

namespace gh {

// Issue #104: mods that come as .7z. sevenZipToZip writes every file of the
// .7z archive at in7z into a .zip at outZip (the same names, folders and
// contents), so the zip installer (mod_sync.hpp) installs it as any other
// mod. 7-Zip's own decoder (LZMA, LZMA2, PPMd, BCJ, BCJ2, ARM and the other
// branch filters, Delta) reads it; an encrypted archive is refused. A solid
// block is unpacked whole, as the decoder does, so the phone needs the memory
// of the largest one. progress(0..1) as files are done. False, with err, when
// it could not: nothing is left at outZip then.
using SevenZipProgress = std::function<void(double)>;
bool sevenZipToZip(const std::string& in7z, const std::string& outZip, std::string& err,
                   const SevenZipProgress& progress = {});

}  // namespace gh
