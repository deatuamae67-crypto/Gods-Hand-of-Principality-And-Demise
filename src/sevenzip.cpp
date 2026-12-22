// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "sevenzip.hpp"

#include <cstdio>
#include <filesystem>
#include <vector>

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX  // 7-Zip's headers bring windows.h in
#endif
#include "7z.h"
#include "7zAlloc.h"
#include "7zCrc.h"
#include "7zFile.h"
#include "Alloc.h"
#include "miniz.h"

namespace gh {

namespace fs = std::filesystem;

namespace {

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// A name as 7-Zip keeps it (UTF-16) in UTF-8, the zip's own.
std::string utf8Of(const UInt16* w) {
    std::string out;
    for (size_t i = 0; w[i]; ++i) {
        uint32_t c = w[i];
        if (c >= 0xD800 && c < 0xDC00 && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (uint32_t(w[i + 1]) - 0xDC00);
            ++i;
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 63));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 63));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        }
    }
    return out;
}

std::string sevenZipError(SRes r) {
    switch (r) {
        case SZ_ERROR_UNSUPPORTED: return "a method this game does not read (an encrypted archive?)";
        case SZ_ERROR_MEM: return "not enough memory for one of its blocks";
        case SZ_ERROR_CRC: return "damaged (a checksum does not match)";
        case SZ_ERROR_DATA: case SZ_ERROR_ARCHIVE: case SZ_ERROR_NO_ARCHIVE: return "not a .7z archive, or a damaged one";
        case SZ_ERROR_INPUT_EOF: return "cut short (not all of it was copied?)";
        case SZ_ERROR_READ: return "could not be read";
        default: return "could not be unpacked (7-Zip error " + std::to_string(int(r)) + ")";
    }
}

}  // namespace

bool sevenZipToZip(const std::string& in7z, const std::string& outZip, std::string& err, const SevenZipProgress& progress) {
    static const bool crcReady = [] {
        CrcGenerateTable();
        return true;
    }();
    (void)crcReady;
    ISzAlloc allocImp = g_Alloc, allocTempImp = g_Alloc;
    CFileInStream archive;
#ifdef _WIN32
    const std::wstring wpath = toPath(in7z).wstring();
    WRes w = InFile_OpenW(&archive.file, wpath.c_str());
#else
    WRes w = InFile_Open(&archive.file, in7z.c_str());
#endif
    if (w != 0) {
        err = "could not be opened";
        return false;
    }
    FileInStream_CreateVTable(&archive);
    archive.wres = 0;
    CLookToRead2 look;
    LookToRead2_CreateVTable(&look, False);
    const size_t kInputBuf = size_t(1) << 18;
    look.buf = static_cast<Byte*>(ISzAlloc_Alloc(&allocImp, kInputBuf));
    if (!look.buf) {
        File_Close(&archive.file);
        err = "not enough memory";
        return false;
    }
    look.bufSize = kInputBuf;
    look.realStream = &archive.vt;
    LookToRead2_INIT(&look)

    CSzArEx db;
    SzArEx_Init(&db);
    SRes res = SzArEx_Open(&db, &look.vt, &allocImp, &allocTempImp);

    mz_zip_archive zip{};
    const std::string part = outZip + ".part";
    bool zipOpen = false;
    if (res == SZ_OK) {
        zipOpen = mz_zip_writer_init_file_v2(&zip, part.c_str(), 0, MZ_ZIP_FLAG_WRITE_ZIP64) != 0;
        if (!zipOpen) err = "could not write " + part;
    }
    UInt32 blockIndex = 0xFFFFFFFF;
    Byte* outBuffer = nullptr;
    size_t outBufferSize = 0;
    std::vector<UInt16> name;
    bool ok = res == SZ_OK && zipOpen;
    for (UInt32 i = 0; ok && i < db.NumFiles; ++i) {
        const size_t len = SzArEx_GetFileNameUtf16(&db, i, nullptr);
        name.assign(len + 1, 0);
        SzArEx_GetFileNameUtf16(&db, i, name.data());
        std::string n = utf8Of(name.data());
        for (char& c : n)
            if (c == '\\') c = '/';
        if (n.empty()) continue;
        if (SzArEx_IsDir(&db, i)) {
            if (n.back() != '/') n += '/';
            ok = mz_zip_writer_add_mem(&zip, n.c_str(), nullptr, 0, 0) != 0;
            if (!ok) err = "could not write " + part;
            continue;
        }
        size_t offset = 0, size = 0;
        res = SzArEx_Extract(&db, &look.vt, i, &blockIndex, &outBuffer, &outBufferSize, &offset, &size, &allocImp, &allocTempImp);
        if (res != SZ_OK) {
            err = n + ": " + sevenZipError(res);
            ok = false;
            break;
        }
        // Fast deflate: the zip is only on its way to mods/.
        ok = mz_zip_writer_add_mem(&zip, n.c_str(), outBuffer + offset, size, MZ_BEST_SPEED) != 0;
        if (!ok) err = "could not write " + n + " into " + part + " (is the storage full?)";
        if (progress && db.NumFiles) progress(double(i + 1) / double(db.NumFiles));
    }
    if (res != SZ_OK && err.empty()) err = sevenZipError(res);
    ISzAlloc_Free(&allocImp, outBuffer);
    SzArEx_Free(&db, &allocImp);
    ISzAlloc_Free(&allocImp, look.buf);
    File_Close(&archive.file);
    if (zipOpen) {
        if (ok && !mz_zip_writer_finalize_archive(&zip)) {
            ok = false;
            err = "could not finish " + part;
        }
        mz_zip_writer_end(&zip);
    }
    std::error_code ec;
    if (!ok) {
        fs::remove(toPath(part), ec);
        return false;
    }
    fs::remove(toPath(outZip), ec);
    fs::rename(toPath(part), toPath(outZip), ec);
    if (ec) {
        fs::remove(toPath(part), ec);
        err = "could not name " + outZip;
        return false;
    }
    return true;
}

}  // namespace gh
