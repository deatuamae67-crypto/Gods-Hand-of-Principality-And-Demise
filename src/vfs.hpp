// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
#pragma once

// Mods read inside their zips (2.9.1). A mod installed in place is its zips,
// mounted at its folder (mods/<folder>): the game finds its files there as if
// they had been unpacked, and nothing of the mod is written out, so it takes
// the room of its zips only. A file the folder itself holds comes first (what
// the player put there, what an editor saved), then each zip in its order.
// Every path the game builds (UTF-8, '/' or '\\') can go through here; outside
// a mounted folder it is the disk as it is.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <streambuf>
#include <string>
#include <vector>

namespace gh::vfs {

struct MountZip {
    std::string path;    // the zip on disk
    std::string prefix;  // what the names of its entries for the mod start with ("<mod>/", "mods/<mod>/" or "")
};
struct Mount {
    std::string folder;  // the mod's folder (mods/<folder>), as the game names it
    std::vector<MountZip> zips;
};
// The whole table, replacing the one before (a zip no longer in it is closed).
void setMounts(std::vector<Mount> mounts);
std::vector<Mount> mounts();
// The mounted folder a path is in, "" when none.
std::string mountOf(const std::string& path);

bool exists(const std::string& path);  // a file or a folder
bool isFile(const std::string& path);
bool isDir(const std::string& path);
bool fileSize(const std::string& path, uint64_t& size);
// When it was last written: a zip's entry, the time the zip gives it.
bool writeTime(const std::string& path, std::filesystem::file_time_type& t);
struct Entry {
    std::string name;
    bool dir = false;
    uint64_t size = 0;
};
// What a folder holds: on the disk and, in a mounted folder, in its zips (a
// name once, the folder's own first); a folder that holds mounted folders
// lists them too. Sorted by name.
std::vector<Entry> list(const std::string& dir);
// The file's bytes, a zip's entry unpacked and checked against its CRC-32.
// False when there is no such file, it cannot be read, or it is bigger than limit.
bool read(const std::string& path, std::string& out, uint64_t limit = UINT64_MAX);
// Its first bytes, at most n (fewer when the file is shorter).
bool readHead(const std::string& path, std::string& out, size_t n);
// Its first headN bytes and, of what follows them, its last tailN at most
// (empty when nothing follows): one pass through a zip's entry.
bool readEnds(const std::string& path, size_t headN, size_t tailN, std::string& head, std::string& tail);
// True when the path is a file read from a zip.
bool inZip(const std::string& path);
// A zip's entry as its zip lists it: its unpacked size and CRC-32 (false for
// a file on the disk). Tells two copies of a file apart without reading them.
bool entryCrc(const std::string& path, uint64_t& size, uint32_t& crc);
// While one is alive on a thread, nothing new is unpacked into the cache
// there (2.9.2): looking for songs reads the ends of each chart, never a
// whole one written out - a start unpacked gigabytes of a pack's JSON charts
// each time, the screen black meanwhile. localPath then gives "" (what is in
// the cache already is still used), openStreambuf throws and Reader::open
// fails for an entry that would have to be unpacked.
class NoUnpack {
public:
    NoUnpack();
    ~NoUnpack();
    NoUnpack(const NoUnpack&) = delete;
    NoUnpack& operator=(const NoUnpack&) = delete;

private:
    bool was_;
};
// Where the file's bytes lie as they are: the file itself (offset 0), or the
// zip that holds it stored (not deflated). Big charts (.ghx, .ghx.zst) are read so.
struct Slice {
    std::string file;
    uint64_t offset = 0, size = 0;
};
bool slice(const std::string& path, Slice& out);
// A name to open the file by, for code that only opens files: the path itself,
// or the zip's entry unpacked into the cache, once (until the zip changes):
// small charts of the game's old formats, a video too big for memory. ""
// when it cannot be (err says why: no room, a damaged entry).
std::string localPath(const std::string& path, std::string* err = nullptr);
// localPath for a file in a zip, the path itself otherwise ("" when a zip's
// entry cannot be unpacked): for the readers that open a file by its name.
std::string openable(const std::string& path);
// The cache's folder; what it holds past `budget` bytes goes, the least
// recently used first (at each start of the game), and more while the disk
// has less free than cacheMargin() - nothing is unpacked into it then either.
void setCacheDir(const std::string& dir, uint64_t budget = uint64_t(1) << 30);
// The room the cache leaves on the disk of `dir`: a twentieth of the disk,
// at least 512 MiB (a phone's storage is never filled by it).
uint64_t cacheMargin(const std::string& dir);
// The file's bytes as a std::streambuf (reads and seeks), for readers that
// take one (GHX's: ghx::set_source_opener): nullptr for a file on the disk
// (open it as it is); for one in a zip, its bytes there (stored), in memory
// (deflated, up to 256 MiB) or in the cache. Throws std::runtime_error (why)
// when it cannot be read.
std::unique_ptr<std::streambuf> openStreambuf(const std::string& path);

// Any of a file's bytes, for readers that look here and there in it (a
// chart's ends, an audio file's header): a file on the disk or stored in a
// zip read where it is, a deflated entry in memory (up to 64 MiB) or from its
// copy in the cache.
class Reader {
public:
    Reader() = default;
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    bool open(const std::string& path);
    uint64_t size() const { return size_; }
    size_t readAt(uint64_t pos, void* dst, size_t n);  // what it read: fewer past the end

private:
    FILE* f_ = nullptr;
    uint64_t base_ = 0, size_ = 0;
    std::string mem_;
    bool inMem_ = false;
};

// A zip's entries, for the install code and the tests.
struct ZipFileEntry {
    std::string name;  // '\\' made '/'
    uint64_t header = 0, packed = 0, size = 0;  // its local header, its bytes in the zip, unpacked
    uint32_t crc = 0;
    uint32_t dosTime = 0;  // its date and time as the zip gives them (MS-DOS: date << 16 | time)
    uint16_t method = 0;  // 0 stored, 8 deflated, 93 Zstandard
    bool dir = false;
};
bool zipEntries(const std::string& zipPath, std::vector<ZipFileEntry>& out);

}  // namespace gh::vfs
