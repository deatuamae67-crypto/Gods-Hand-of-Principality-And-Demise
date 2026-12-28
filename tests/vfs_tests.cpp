// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Mods read inside their zips (2.9.1): the zip directory read by vfs.cpp
// (stored, deflated and Zstandard entries), a mounted folder seen as the disk
// would be (the folder's own files first), every way a file is read from a
// zip (whole, its ends, a slice, a copy in the cache, a streambuf, a Reader),
// a seekable .zst read where it is in a zip; and mods installed so: kept zips,
// changes and their undo, the player's files, an unpacked install converted,
// a pack installed in part when the disk has no room for all of it.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <iterator>
#include <string>
#include <vector>

#include "miniz.h"
#include "mod_install.hpp"
#include "mod_sync.hpp"
#include "scene.hpp"
#include "vfs.hpp"
#include "zst_file.hpp"
#include "zst_pack.hpp"
#include "zstd.h"

using namespace gh;
namespace fs = std::filesystem;

extern int g_fail, g_pass;
#define VCHECK(cond)                                                             \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

std::string str(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
std::string get(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// A zip written by hand, each entry with its own method (miniz writes no
// Zstandard): 0 stored, 8 deflated, 93 Zstandard.
struct RawEntry {
    std::string name, data;
    int method = 0;
    uint32_t dos = (uint32_t(44) << 25 | 5u << 21 | 6u << 16) | (7u << 11 | 8u << 5 | 5u);  // 2024-05-06 07:08:10
};
void le16(std::string& s, uint32_t v) {
    s += char(v & 0xFF);
    s += char((v >> 8) & 0xFF);
}
void le32(std::string& s, uint32_t v) {
    le16(s, v & 0xFFFF);
    le16(s, v >> 16);
}
std::string packed(const RawEntry& e) {
    if (e.method == 8) {
        size_t n = 0;
        void* p = tdefl_compress_mem_to_heap(e.data.data(), e.data.size(), &n, TDEFL_DEFAULT_MAX_PROBES);
        std::string out(static_cast<const char*>(p), n);
        mz_free(p);
        return out;
    }
    if (e.method == 93) {
        std::string out(ZSTD_compressBound(e.data.size()), '\0');
        out.resize(ZSTD_compress(out.data(), out.size(), e.data.data(), e.data.size(), 3));
        return out;
    }
    return e.data;
}
std::string rawZip(const std::vector<RawEntry>& es) {
    std::string out, cd;
    for (const RawEntry& e : es) {
        const std::string p = packed(e);
        const uint32_t crc = uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(e.data.data()), e.data.size()));
        const uint32_t at = uint32_t(out.size());
        le32(out, 0x04034b50);
        le16(out, 63);
        le16(out, 0);
        le16(out, uint32_t(e.method));
        le32(out, e.dos);
        le32(out, crc);
        le32(out, uint32_t(p.size()));
        le32(out, uint32_t(e.data.size()));
        le16(out, uint32_t(e.name.size()));
        le16(out, 0);
        out += e.name + p;
        le32(cd, 0x02014b50);
        le16(cd, 63);
        le16(cd, 63);
        le16(cd, 0);
        le16(cd, uint32_t(e.method));
        le32(cd, e.dos);
        le32(cd, crc);
        le32(cd, uint32_t(p.size()));
        le32(cd, uint32_t(e.data.size()));
        le16(cd, uint32_t(e.name.size()));
        le16(cd, 0);
        le16(cd, 0);
        le16(cd, 0);
        le16(cd, 0);
        le32(cd, 0);
        le32(cd, at);
        cd += e.name;
    }
    const uint32_t cdAt = uint32_t(out.size());
    out += cd;
    le32(out, 0x06054b50);
    le16(out, 0);
    le16(out, 0);
    le16(out, uint32_t(es.size()));
    le16(out, uint32_t(es.size()));
    le32(out, uint32_t(cd.size()));
    le32(out, cdAt);
    le16(out, 0);
    return out;
}
std::string minizZip(const std::vector<std::pair<std::string, std::string>>& files) {
    mz_zip_archive z{};
    mz_zip_writer_init_heap_v2(&z, 0, 0, 0);
    for (const auto& f : files) mz_zip_writer_add_mem(&z, f.first.c_str(), f.second.data(), f.second.size(), MZ_DEFAULT_COMPRESSION);
    void* buf = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&z, &buf, &size);
    std::string out(static_cast<const char*>(buf), size);
    mz_free(buf);
    mz_zip_writer_end(&z);
    return out;
}
std::string pattern(size_t n, unsigned seed) {
    std::string s(n, '\0');
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1103515245u + 12345u;
        s[i] = char("abcdefgh"[(x >> 16) & 7]);
    }
    return s;
}

void testZipDirectoryAndReads() {
    const fs::path root = fs::temp_directory_path() / "gh_vfs_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string big = pattern(300000, 1), mid = pattern(70000, 2), small = "small file";
    const fs::path zp = root / "kept" / "mod.zip";
    put(zp, rawZip({{"Mod/data/song/song.json", big, 8},
                    {"Mod/songs/song/Inst.ogg", mid, 0},
                    {"Mod/images/a.png", small, 93},
                    {"Mod/../evil.txt", "x", 0},
                    {"Mod/images/sub/", "", 0}}));
    std::vector<vfs::ZipFileEntry> es;
    VCHECK(vfs::zipEntries(str(zp), es) && es.size() == 5);
    VCHECK(es.size() == 5 && es[0].method == 8 && es[1].method == 0 && es[2].method == 93 && es[4].dir);
    VCHECK(es.size() == 5 && es[0].size == big.size() && es[1].packed == mid.size());

    const std::string mod = str(root / "mods" / "Mod");
    vfs::setCacheDir(str(root / "cache"));
    vfs::setMounts({{mod, {{str(zp), "Mod/"}}}});
    VCHECK(vfs::mountOf(mod + "/images/a.png") == mod && vfs::mountOf(str(root / "elsewhere")).empty());
    VCHECK(vfs::isDir(mod) && vfs::isDir(mod + "/data") && vfs::isDir(mod + "/images/sub") && !vfs::isFile(mod + "/data"));
    VCHECK(vfs::isFile(mod + "/data/song/song.json") && vfs::inZip(mod + "/data/song/song.json"));
    VCHECK(!vfs::exists(mod + "/../evil.txt") && !vfs::exists(str(root / "mods" / "evil.txt")));
    VCHECK(vfs::isFile(mod + "/IMAGES/A.PNG"));  // mods made on Windows name their files in any case
    uint64_t size = 0;
    VCHECK(vfs::fileSize(mod + "/songs/song/Inst.ogg", size) && size == mid.size());
    fs::file_time_type t{};
    VCHECK(vfs::writeTime(mod + "/images/a.png", t));

    // Listed: the mounted folder in mods/ (no such folder on the disk), its zip's folders and files.
    auto names = [](const std::vector<vfs::Entry>& v) {
        std::string s;
        for (const vfs::Entry& e : v) s += e.name + (e.dir ? "/" : "") + " ";
        return s;
    };
    VCHECK(names(vfs::list(str(root / "mods"))) == "Mod/ ");
    VCHECK(names(vfs::list(mod)) == "data/ images/ songs/ ");
    VCHECK(names(vfs::list(mod + "/images")) == "a.png sub/ ");

    // Read whole, each method; its first bytes; its ends.
    std::string out;
    VCHECK(vfs::read(mod + "/data/song/song.json", out) && out == big);
    VCHECK(vfs::read(mod + "/songs/song/Inst.ogg", out) && out == mid);
    VCHECK(vfs::read(mod + "/images/a.png", out) && out == small);
    VCHECK(!vfs::read(mod + "/data/song/song.json", out, 1000));  // past the limit
    VCHECK(vfs::readHead(mod + "/data/song/song.json", out, 16) && out == big.substr(0, 16));
    std::string head, tail;
    VCHECK(vfs::readEnds(mod + "/data/song/song.json", 100, 200, head, tail) && head == big.substr(0, 100) &&
           tail == big.substr(big.size() - 200));
    VCHECK(vfs::readEnds(mod + "/images/a.png", 4, 100, head, tail) && head == "smal" && tail == "l file");

    // A stored entry where it lies; a deflated one copied into the cache, once.
    vfs::Slice sl;
    VCHECK(vfs::slice(mod + "/songs/song/Inst.ogg", sl) && sl.file == str(zp) && sl.size == mid.size() &&
           get(zp).substr(size_t(sl.offset), size_t(sl.size)) == mid);
    VCHECK(!vfs::slice(mod + "/data/song/song.json", sl));
    std::string err;
    const std::string lp = vfs::localPath(mod + "/data/song/song.json", &err);
    VCHECK(!lp.empty() && lp != mod + "/data/song/song.json" && get(fs::path(std::u8string(lp.begin(), lp.end()))) == big);
    VCHECK(vfs::localPath(mod + "/data/song/song.json") == lp && vfs::openable(mod + "/data/song/song.json") == lp);
    VCHECK(vfs::openable(str(zp)) == str(zp));  // a file on the disk is opened as it is

    // A streambuf (GHX's reader) and a Reader, both seeking.
    for (const std::string& name : {std::string("/songs/song/Inst.ogg"), std::string("/data/song/song.json")}) {
        const std::string& want = name.find("Inst") != std::string::npos ? mid : big;
        std::unique_ptr<std::streambuf> sb = vfs::openStreambuf(mod + name);
        VCHECK(sb != nullptr);
        if (sb) {
            std::istream in(sb.get());
            in.seekg(std::streamoff(want.size() - 50));
            std::string got(50, '\0');
            in.read(got.data(), 50);
            VCHECK(in.gcount() == 50 && got == want.substr(want.size() - 50));
            in.clear();
            in.seekg(10);
            got.assign(20, '\0');
            in.read(got.data(), 20);
            VCHECK(got == want.substr(10, 20));
        }
        vfs::Reader r;
        VCHECK(r.open(mod + name) && r.size() == want.size());
        char buf[64];
        VCHECK(r.readAt(want.size() - 10, buf, 64) == 10 && std::string(buf, 10) == want.substr(want.size() - 10));
        VCHECK(r.readAt(1234, buf, 64) == 64 && std::string(buf, 64) == want.substr(1234, 64));
    }
    VCHECK(vfs::openStreambuf(str(zp)) == nullptr);  // on the disk: opened as it is

    // The folder's own file comes first; a damaged entry is not read.
    put(root / "mods" / "Mod" / "images" / "a.png", "the player's");
    VCHECK(vfs::read(mod + "/images/a.png", out) && out == "the player's" && !vfs::inZip(mod + "/images/a.png"));
    VCHECK(names(vfs::list(mod + "/images")) == "a.png sub/ ");
    {
        VCHECK(vfs::slice(mod + "/songs/song/Inst.ogg", sl));
        std::string bytes = get(zp);
        bytes[size_t(sl.offset) + 5] ^= 1;
        put(root / "kept" / "bad.zip", bytes);
        vfs::setMounts({{mod, {{str(root / "kept" / "bad.zip"), "Mod/"}}}});
        VCHECK(!vfs::read(mod + "/songs/song/Inst.ogg", out));
        VCHECK(vfs::read(mod + "/images/a.png", out) && out == "the player's");
    }
    vfs::setMounts({});
    VCHECK(!vfs::exists(mod + "/songs/song/Inst.ogg"));
    fs::remove_all(root, ec);
}

// A .ghx.zst stored in a zip is read where it lies, frame by frame.
void testZstInZip() {
    const fs::path root = fs::temp_directory_path() / "gh_vfs_zst_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string data = pattern(1 << 20, 7);
    const std::string zst = zstSeekableRaw(data, 100000);
    const fs::path zp = root / "kept" / "every.zip";
    put(zp, rawZip({{"data/x/x-GHX.ghx.zst", zst, 0}, {"README.txt", "read me", 8}}));
    const std::string mod = str(root / "mods" / "every");
    vfs::setMounts({{mod, {{str(zp), ""}}}});
    const std::string path = mod + "/data/x/x-GHX.ghx.zst";
    uint64_t size = 0;
    std::string err;
    VCHECK(zst::seekableSize(path, size, err) && size == data.size());
    zst::File f;
    VCHECK(f.open(path, err) && f.size() == data.size() && f.frames() == 11);
    std::string got(5000, '\0');
    VCHECK(f.read(999000, got.data(), got.size(), err) && got == data.substr(999000, 5000));
    VCHECK(f.read(0, got.data(), 100, err) && got.compare(0, 100, data, 0, 100) == 0);
    // Unpacked out of the zip too (godshand --convert x.ghx.zst x.ghx).
    VCHECK(zst::unpack(path, str(root / "out.ghx"), err) && get(root / "out.ghx") == data);
    vfs::setMounts({});
    fs::remove_all(root, ec);
}

modsync::InstallOptions packOptions(const std::string& name, const std::string& sha) {
    modsync::InstallOptions opt;
    opt.wholePack = true;
    opt.source = "pack";
    opt.inPlace = true;
    opt.zipInfo = {{name, sha, 10, ""}};
    return opt;
}

void testInstallInPlace() {
    const fs::path root = fs::temp_directory_path() / "gh_inplace_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string mods = str(root / "mods") + "/";
    const std::string pack = mods + "Pack";
    fs::create_directories(root / "mods");
    const fs::path v1 = root / "dl" / "GodsHand-mod-pack.zip";
    put(v1, minizZip({{"Pack/data/s1/s1.json", "chart 1"},
                      {"Pack/songs/s1/Inst.ogg", "inst 1"},
                      {"Pack/images/a.png", "a v1"},
                      {"Pack/images/b.png", "b v1"}}));
    modsync::InstallResult res;
    modsync::InstallOptions opt = packOptions("GodsHand-mod-pack.zip", "aaaa");
    VCHECK(modsync::installZips(mods, {str(v1)}, opt, res) && res.folder == "Pack");
    const fs::path kept = root / "mods" / ".installed" / "GodsHand-mod-pack.zip";
    VCHECK(fs::exists(kept) && !fs::exists(v1));  // moved where it is kept, nothing unpacked
    VCHECK(!fs::exists(root / "mods" / "Pack" / "images" / "a.png"));
    modsync::Record rec;
    VCHECK(modsync::loadRecord(mods, "Pack", rec) && rec.inPlace && rec.files.size() == 4 && rec.zips.size() == 1 &&
           rec.zips[0].prefix == "Pack/");
    std::string out;
    VCHECK(vfs::read(pack + "/images/a.png", out) && out == "a v1" && vfs::isFile(pack + "/songs/s1/Inst.ogg"));
    put(root / "mods" / "Pack" / "mine.txt", "the player's own file");

    // The next version: a.png changed, b.png and song s1 gone, song s2 new.
    const fs::path v2 = root / "dl2" / "GodsHand-mod-pack.zip";
    put(v2, minizZip({{"Pack/data/s2/s2.json", "chart 2"}, {"Pack/songs/s2/Inst.ogg", "inst 2"}, {"Pack/images/a.png", "a v2"}}));
    opt = packOptions("GodsHand-mod-pack.zip", "bbbb");
    VCHECK(modsync::installZips(mods, {str(v2)}, opt, res));
    VCHECK(res.diff.changed == std::vector<std::string>{"images/a.png"} && res.diff.songsAdded == std::vector<std::string>{"s2"});
    VCHECK(vfs::read(pack + "/images/a.png", out) && out == "a v2" && !vfs::exists(pack + "/images/b.png"));
    VCHECK(!vfs::exists(pack + "/songs/s1") && vfs::isFile(pack + "/songs/s2/Inst.ogg"));
    VCHECK(vfs::read(pack + "/mine.txt", out) && out == "the player's own file");
    VCHECK(modsync::undoInfo(mods, "Pack").exists);

    // Remove changes: the first zip back.
    std::string msg;
    VCHECK(modsync::undoChanges(mods, "Pack", msg));
    VCHECK(vfs::read(pack + "/images/a.png", out) && out == "a v1" && vfs::read(pack + "/images/b.png", out) && out == "b v1");
    VCHECK(!vfs::exists(pack + "/songs/s2") && modsync::loadRecord(mods, "Pack", rec) && rec.zips[0].sha256 == "aaaa");
    VCHECK(!modsync::undoInfo(mods, "Pack").exists);

    // A file of the player's in the way of a changed one: put aside, and back with the undo.
    put(root / "mods" / "Pack" / "images" / "a.png", "edited by the player");
    put(root / "mods" / "Pack" / "images" / "b.png", "b edited, not in the change");
    put(v2, minizZip({{"Pack/data/s2/s2.json", "chart 2"}, {"Pack/images/a.png", "a v2"}, {"Pack/images/b.png", "b v1"}}));
    VCHECK(modsync::installZips(mods, {str(v2)}, opt, res) && res.message.find("put aside") != std::string::npos);
    VCHECK(vfs::read(pack + "/images/a.png", out) && out == "a v2");
    VCHECK(vfs::read(pack + "/images/b.png", out) && out == "b edited, not in the change");
    VCHECK(modsync::undoChanges(mods, "Pack", msg));
    VCHECK(vfs::read(pack + "/images/a.png", out) && out == "edited by the player" && !vfs::inZip(pack + "/images/a.png"));
    fs::remove(root / "mods" / "Pack" / "images" / "a.png", ec);
    fs::remove(root / "mods" / "Pack" / "images" / "b.png", ec);

    // Remove pack: its zips go; the player's files stay.
    VCHECK(modsync::removeMod(mods, "Pack", msg) && !fs::exists(kept) && !modsync::loadRecord(mods, "Pack", rec));
    VCHECK(!vfs::exists(pack + "/images/a.png") && get(root / "mods" / "Pack" / "mine.txt") == "the player's own file");
    fs::remove_all(root, ec);
}

// A pack installed unpacked (2.9.0) whose zip was kept: read in it from
// then on, the unpacked files as the zip has them freed, the player's stay.
void testConvertUnpacked() {
    const fs::path root = fs::temp_directory_path() / "gh_convert_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string mods = str(root / "mods") + "/";
    fs::create_directories(root / "mods");
    const std::string zipBytes = minizZip({{"Old/data/s/s.json", "chart"}, {"Old/images/a.png", "a"}, {"Old/images/b.png", "b"}});
    put(root / "dl" / "GodsHand-mod-old.zip", zipBytes);
    modsync::InstallOptions opt;
    opt.wholePack = true;
    opt.source = "pack";
    opt.zipInfo = {{"GodsHand-mod-old.zip", "cccc", zipBytes.size(), ""}};
    modsync::InstallResult res;
    VCHECK(modsync::installZips(mods, {str(root / "dl" / "GodsHand-mod-old.zip")}, opt, res) && res.written == 3);
    put(root / "mods" / ".installed" / "GodsHand-mod-old.zip", zipBytes);  // as MOD PACKS kept it
    put(root / "mods" / "Old" / "images" / "b.png", "changed by the player");
    put(root / "mods" / "Old" / "mine.txt", "mine");
    std::string report;
    VCHECK(modsync::convertToInPlace(mods, report) == 1 && report.find("read inside its zip") != std::string::npos);
    modsync::Record rec;
    VCHECK(modsync::loadRecord(mods, "Old", rec) && rec.inPlace && rec.zips[0].prefix == "Old/");
    VCHECK(!fs::exists(root / "mods" / "Old" / "data") && !fs::exists(root / "mods" / "Old" / "images" / "a.png"));
    modsync::mountInstalled(mods);
    std::string out;
    const std::string old = mods + "Old";
    VCHECK(vfs::read(old + "/images/a.png", out) && out == "a" && vfs::read(old + "/data/s/s.json", out) && out == "chart");
    VCHECK(vfs::read(old + "/images/b.png", out) && out == "changed by the player" && vfs::read(old + "/mine.txt", out));
    VCHECK(modsync::convertToInPlace(mods, report) == 0);  // once

    // An unpacked install without its zip kept stays unpacked.
    put(root / "dl" / "GodsHand-mod-other.zip", minizZip({{"Other/images/c.png", "c"}}));
    opt.zipInfo = {{"GodsHand-mod-other.zip", "dddd", 0, ""}};
    VCHECK(modsync::installZips(mods, {str(root / "dl" / "GodsHand-mod-other.zip")}, opt, res));
    VCHECK(modsync::convertToInPlace(mods, report) == 0 && get(root / "mods" / "Other" / "images" / "c.png") == "c");
    vfs::setMounts({});
    fs::remove_all(root, ec);
}

// No room for all of a pack's zips: the big ones were left out (not
// downloaded); what the mod had of them stays, read in their kept zips, and
// their digests are forgotten so the pack still shows changed.
void testPartialPack() {
    const fs::path root = fs::temp_directory_path() / "gh_partial_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string mods = str(root / "mods") + "/";
    fs::create_directories(root / "mods");
    put(root / "dl" / "GodsHand-mod-big.zip", minizZip({{"Big/data/s/s.json", "small v1"}}));
    put(root / "dl" / "GodsHand-mod-big-2.zip", minizZip({{"Big/songs/s/Inst.ogg", "huge v1"}}));
    modsync::InstallOptions opt;
    opt.wholePack = true;
    opt.source = "pack";
    opt.inPlace = true;
    opt.zipInfo = {{"GodsHand-mod-big.zip", "s1", 10, ""}, {"GodsHand-mod-big-2.zip", "h1", 10, ""}};
    modsync::InstallResult res;
    VCHECK(modsync::installZips(mods, {str(root / "dl" / "GodsHand-mod-big.zip"), str(root / "dl" / "GodsHand-mod-big-2.zip")}, opt, res));
    // Version 2: only the small zip downloaded.
    put(root / "dl" / "GodsHand-mod-big.zip", minizZip({{"Big/data/s/s.json", "small v2"}}));
    opt.zipInfo = {{"GodsHand-mod-big.zip", "s2", 10, ""}};
    opt.leftOut = {"GodsHand-mod-big-2.zip"};
    VCHECK(modsync::installZips(mods, {str(root / "dl" / "GodsHand-mod-big.zip")}, opt, res));
    std::string out;
    const std::string big = mods + "Big";
    VCHECK(vfs::read(big + "/data/s/s.json", out) && out == "small v2");
    VCHECK(vfs::read(big + "/songs/s/Inst.ogg", out) && out == "huge v1");
    modsync::Record rec;
    VCHECK(modsync::loadRecord(mods, "Big", rec) && rec.zips.size() == 2 && rec.zips[1].name == "GodsHand-mod-big-2.zip" &&
           rec.zips[1].sha256.empty() && rec.files.size() == 2);
    vfs::setMounts({});
    fs::remove_all(root, ec);
}

// A zip dropped into mods/: read where it is kept (.installed/), not unpacked.
void testDroppedZip() {
    const fs::path root = fs::temp_directory_path() / "gh_dropped_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string mods = str(root / "mods");
    put(root / "mods" / "Cool Mod.zip", rawZip({{"data/x/x.json", "chart", 93}, {"images/y.png", "png", 0}}));
    std::string report;
    VCHECK(installModZips(mods, report, {}) == 1);
    VCHECK(!fs::exists(root / "mods" / "Cool Mod.zip") && fs::exists(root / "mods" / ".installed" / "Cool Mod.zip"));
    std::string out;
    VCHECK(vfs::read(mods + "/Cool Mod/data/x/x.json", out) && out == "chart");
    bool listed = false;
    for (const vfs::Entry& e : vfs::list(mods)) listed = listed || (e.name == "Cool Mod" && e.dir);
    VCHECK(listed);
    vfs::setMounts({});
    fs::remove_all(root, ec);
}

// Issue #222: a mod read inside its zip shows its pictures - its characters'
// atlases, its icons, its stages' images (their sizes were read from the
// disk alone, so none of them was found).
void testModPicturesInZip() {
    const fs::path root = fs::temp_directory_path() / "gh_vfs_pictures";
    std::error_code ec;
    fs::remove_all(root, ec);
    std::string png("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
    png += std::string("\0\0\x01\x2c\0\0\0\x96", 8);  // 300 x 150
    png += std::string(40, '\0');
    const std::string xml =
        R"(<TextureAtlas imagePath="bf.png"><SubTexture name="idle0000" x="0" y="0" width="150" height="150"/></TextureAtlas>)";
    const fs::path zp = root / "mods" / ".installed" / "mod.zip";
    put(zp, rawZip({{"Mod/images/characters/bf.png", png, 8},
                    {"Mod/images/characters/bf.xml", xml, 8},
                    {"Mod/images/icons/icon-bf.png", png, 93},
                    {"Mod/images/stage/back.png", png, 0}}));
    const std::string mod = str(root / "mods" / "Mod");
    vfs::setMounts({{mod, {{str(zp), "Mod/"}}}});
    scene::Files files;
    files.setRoots({mod + "/"});
    scene::GraphicCache cache(files);
    const scene::GraphicPtr bf = cache.atlas("characters/bf");
    VCHECK(bf && bf->sizes.size() == 1 && bf->sizes[0] == std::make_pair(300, 150) && bf->frames.size() == 1);
    VCHECK(!bf->noFrameData);
    // Issue #254: no XML beside it - one frame, the whole picture, marked as
    // a picture Flixel would give no frames (checkEmptyFrame).
    const scene::GraphicPtr plain = cache.atlas("stage/back");
    VCHECK(plain && plain->frames.size() == 1 && plain->frames[0].fw == 300 && plain->noFrameData);
    VCHECK(cache.image("stage/back") != plain && !cache.image("stage/back")->noFrameData);
    const scene::GraphicPtr icon = cache.image("icons/icon-bf", 150);
    VCHECK(icon && icon->frames.size() == 2 && icon->healthIcon);
    const scene::GraphicPtr back = cache.image("stage/back");
    VCHECK(back && back->sizes[0] == std::make_pair(300, 150));
    VCHECK(!cache.image("stage/none") && cache.missing.size() == 1);
    vfs::setMounts({});
    fs::remove_all(root, ec);
}

}  // namespace

void runVfsTests() {
    testZipDirectoryAndReads();
    testZstInZip();
    testInstallInPlace();
    testConvertUnpacked();
    testPartialPack();
    testDroppedZip();
    testModPicturesInZip();
}
