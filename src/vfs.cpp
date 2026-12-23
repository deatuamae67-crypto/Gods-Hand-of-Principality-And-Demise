// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "vfs.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "common.hpp"
#include "miniz.h"
#include "zstd.h"

namespace gh::vfs {

namespace fs = std::filesystem;

namespace {

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

FILE* openRead(const std::string& p) {
#if defined(_WIN32)
    return _wfopen(toPath(p).wstring().c_str(), L"rb");
#else
    return std::fopen(p.c_str(), "rb");
#endif
}
FILE* openWrite(const fs::path& p) {
#if defined(_WIN32)
    return _wfopen(p.wstring().c_str(), L"wb");
#else
    return std::fopen(p.c_str(), "wb");
#endif
}
struct File {
    FILE* f = nullptr;
    explicit File(FILE* fp) : f(fp) {}
    ~File() {
        if (f) std::fclose(f);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
};
bool seek64(FILE* f, uint64_t pos) {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<long long>(pos), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}
bool readAt(FILE* f, uint64_t pos, void* to, size_t n) { return seek64(f, pos) && std::fread(to, 1, n, f) == n; }

uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t rd64(const unsigned char* p) { return uint64_t(rd32(p)) | uint64_t(rd32(p + 4)) << 32; }

// "a\b//c/./d/../e/" -> "a/b/c/e"; a leading "/" or "//" (a network share) stays.
std::string norm(const std::string& in) {
    std::string p = in;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string lead;
    size_t i = 0;
    if (p.rfind("//", 0) == 0) lead = "//", i = 2;
    else if (!p.empty() && p[0] == '/') lead = "/", i = 1;
    std::vector<std::string_view> parts;
    const std::string_view sv(p);
    while (i <= sv.size()) {
        size_t s = sv.find('/', i);
        if (s == std::string_view::npos) s = sv.size();
        const std::string_view part = sv.substr(i, s - i);
        i = s + 1;
        if (part.empty() || part == ".") continue;
        if (part == ".." && !parts.empty() && parts.back() != "..") {
            parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    std::string out = lead;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k) out += '/';
        out.append(parts[k]);
    }
    return out;
}

// A name the zip may hold for the mod: no "..", not absolute, not a drive.
bool safeName(const std::string& n) {
    if (n.empty() || n[0] == '/' || n.find(':') != std::string::npos) return false;
    size_t p = 0;
    while (p <= n.size()) {
        size_t s = n.find('/', p);
        if (s == std::string::npos) s = n.size();
        if (s - p == 2 && n.compare(p, 2, "..") == 0) return false;
        p = s + 1;
    }
    return true;
}

// ------------------------------------------------------------ zip index --

struct ZEntry {
    uint64_t header = 0, packed = 0, size = 0;
    uint32_t crc = 0, dos = 0;
    uint16_t method = 0;
};
struct ZipIndex {
    std::string path;
    uint64_t fileSize = 0;
    fs::file_time_type time{};
    std::unordered_map<std::string, ZEntry> files;   // entry name -> entry
    std::unordered_set<std::string> dirs;             // "a/b/": every folder an entry is in
    std::unordered_map<std::string, std::string> lower;  // lowercase name ("dir/" for a folder) -> name
    std::unordered_map<std::string, std::vector<std::pair<std::string, bool>>> kids;  // "a/" ("" the top) -> (name, folder)

    const ZEntry* file(const std::string& name) const {
        auto it = files.find(name);
        if (it != files.end()) return &it->second;
        // Mods made on Windows name their files in any case.
        auto lo = lower.find(toLower(name));
        if (lo == lower.end()) return nullptr;
        it = files.find(lo->second);
        return it == files.end() ? nullptr : &it->second;
    }
    // The folder's name as the zip writes it ("a/b/"), "" when there is none.
    std::string dir(const std::string& name) const {
        std::string d = name.empty() || name.back() == '/' ? name : name + '/';
        if (dirs.count(d)) return d;
        auto lo = lower.find(toLower(d));
        return lo == lower.end() ? std::string() : lo->second;
    }
};

std::shared_ptr<const ZipIndex> buildIndex(const std::string& zipPath) {
    auto idx = std::make_shared<ZipIndex>();
    idx->path = zipPath;
    std::error_code ec;
    idx->fileSize = fs::file_size(toPath(zipPath), ec);
    if (ec) return nullptr;
    idx->time = fs::last_write_time(toPath(zipPath), ec);
    std::vector<ZipFileEntry> entries;
    if (!zipEntries(zipPath, entries)) return nullptr;
    std::map<std::string, std::set<std::pair<std::string, bool>>> kids;
    auto addDirs = [&](const std::string& parent) {  // "a/b/" and the folders it is in
        std::string d = parent;
        while (!d.empty() && idx->dirs.insert(d).second) {
            idx->lower.emplace(toLower(d), d);
            const size_t cut = d.find_last_of('/', d.size() - 2);
            const std::string up = cut == std::string::npos ? "" : d.substr(0, cut + 1);
            kids[up].insert({d.substr(up.size(), d.size() - up.size() - 1), true});
            d = up;
        }
    };
    for (const ZipFileEntry& e : entries) {
        if (!safeName(e.name)) continue;
        if (e.dir) {
            addDirs(e.name);
            continue;
        }
        const size_t cut = e.name.find_last_of('/');
        const std::string parent = cut == std::string::npos ? "" : e.name.substr(0, cut + 1);
        if (!idx->files.emplace(e.name, ZEntry{e.header, e.packed, e.size, e.crc, e.dosTime, e.method}).second) continue;
        idx->lower.emplace(toLower(e.name), e.name);
        kids[parent].insert({e.name.substr(parent.size()), false});
        addDirs(parent);
    }
    for (auto& [d, names] : kids) idx->kids[d].assign(names.begin(), names.end());
    return idx;
}

// --------------------------------------------------------------- mounts --

struct MountN {
    std::string folder, folderLower;  // normalized
    struct Z {
        std::string path, prefix;
        std::shared_ptr<const ZipIndex> idx;  // null: not a readable zip
    };
    std::vector<Z> zips;
};
struct Table {
    std::vector<Mount> given;
    std::vector<MountN> mounts;
};
std::mutex g_mu;  // the table and the cache dir
std::shared_ptr<const Table> g_table = std::make_shared<Table>();
std::string g_cacheDir;
std::mutex g_extractMu;
thread_local bool t_noUnpack = false;  // NoUnpack (vfs.hpp)

std::shared_ptr<const Table> table() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_table;
}

// The mount a normalized path is in (the longest folder), and the path in it ("" the folder itself).
const MountN* mountFor(const Table& t, const std::string& np, std::string& rel) {
    const MountN* best = nullptr;
    std::string lowerNp;
    for (int pass = 0; pass < 2 && !best; ++pass) {
        if (pass == 1) lowerNp = toLower(np);
        const std::string& p = pass == 0 ? np : lowerNp;
        for (const MountN& m : t.mounts) {
            const std::string& f = pass == 0 ? m.folder : m.folderLower;
            if (f.empty() || (best && best->folder.size() >= f.size())) continue;
            if (p.size() == f.size() ? p == f : p.size() > f.size() && p[f.size()] == '/' && p.compare(0, f.size(), f) == 0) best = &m;
        }
    }
    if (best) rel = np.size() > best->folder.size() ? np.substr(best->folder.size() + 1) : "";
    return best;
}

struct Loc {
    bool found = false, dir = false, disk = false;
    std::shared_ptr<const Table> t;  // keeps what the pointers below point into
    std::string zipPath;
    const ZEntry* entry = nullptr;  // a file in a zip
};

bool locate(const std::string& path, Loc& out) {
    out = Loc{};
    if (path.empty()) return false;
    std::error_code ec;
    const fs::file_status st = fs::status(toPath(path), ec);
    if (!ec && fs::exists(st)) {
        out.found = out.disk = true;
        out.dir = fs::is_directory(st);
        return true;
    }
    out.t = table();
    if (out.t->mounts.empty()) return false;
    const std::string np = norm(path);
    std::string rel;
    const MountN* m = mountFor(*out.t, np, rel);
    if (!m) return false;
    if (rel.empty()) {
        out.found = out.dir = true;  // the mod's folder, even when the disk has none
        return true;
    }
    for (const MountN::Z& z : m->zips) {
        if (!z.idx) continue;
        const std::string name = z.prefix + rel;
        if (const ZEntry* e = z.idx->file(name)) {
            out.found = true;
            out.zipPath = z.path;
            out.entry = e;
            return true;
        }
        if (!z.idx->dir(name).empty()) {
            out.found = out.dir = true;
            return true;
        }
    }
    return false;
}

bool dataAt(FILE* f, const ZEntry& e, uint64_t& at) {
    unsigned char h[30];
    if (!readAt(f, e.header, h, sizeof h) || rd32(h) != 0x04034b50) return false;
    at = e.header + 30 + rd16(h + 26) + rd16(h + 28);
    return true;
}

// The whole entry, unpacked and checked.
bool readEntry(const std::string& zipPath, const ZEntry& e, std::string& out, uint64_t limit) {
    out.clear();
    if (e.size > limit || e.size > uint64_t(SIZE_MAX / 2) || e.packed > uint64_t(SIZE_MAX / 2)) return false;
    File f(openRead(zipPath));
    uint64_t at = 0;
    if (!f.f || !dataAt(f.f, e, at)) return false;
    if (e.method == 0) {
        if (e.packed != e.size) return false;
        out.resize(size_t(e.size));
        if (e.size && !readAt(f.f, at, out.data(), out.size())) return false;
    } else if (e.method == 8 || e.method == 93) {
        std::string packed(size_t(e.packed), '\0');
        if (e.packed && !readAt(f.f, at, packed.data(), packed.size())) return false;
        out.resize(size_t(e.size));
        if (e.method == 8) {
            const size_t got = e.size ? tinfl_decompress_mem_to_mem(out.data(), out.size(), packed.data(), packed.size(), 0) : 0;
            if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != out.size()) return false;
        } else {
            const size_t got = ZSTD_decompress(out.data(), out.size(), packed.data(), packed.size());
            if (ZSTD_isError(got) || got != out.size()) return false;
        }
    } else {
        return false;  // another method (an old zip's): not read
    }
    if (mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(out.data()), out.size()) != e.crc) {
        out.clear();
        return false;
    }
    return true;
}

// Unpacks an entry as it is read: sink(bytes, n) takes each part and returns
// false to stop (then the CRC is not checked). Bytes in the zip for stored,
// deflated and Zstandard entries.
template <class Sink>
bool streamEntry(const std::string& zipPath, const ZEntry& e, Sink&& sink, bool& stopped) {
    stopped = false;
    File f(openRead(zipPath));
    uint64_t at = 0;
    if (!f.f || !dataAt(f.f, e, at) || !seek64(f.f, at)) return false;
    constexpr size_t kIn = 1 << 20, kOut = 4 << 20;
    std::vector<unsigned char> in(kIn), out(kOut);
    uint32_t crc = MZ_CRC32_INIT;
    uint64_t left = e.packed, made = 0;
    auto give = [&](const unsigned char* p, size_t n) {
        if (!n) return true;
        crc = uint32_t(mz_crc32(crc, p, n));
        made += n;
        if (!sink(reinterpret_cast<const char*>(p), n)) {
            stopped = true;
            return false;
        }
        return true;
    };
    if (e.method == 0) {
        if (e.packed != e.size) return false;
        while (left) {
            const size_t n = size_t(std::min<uint64_t>(left, kOut));
            if (std::fread(out.data(), 1, n, f.f) != n) return false;
            left -= n;
            if (!give(out.data(), n)) return true;
        }
    } else if (e.method == 8) {
        mz_stream s{};
        if (mz_inflateInit2(&s, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) return false;
        struct End {
            mz_stream* s;
            ~End() { mz_inflateEnd(s); }
        } end{&s};
        int r = MZ_OK;
        while (r != MZ_STREAM_END) {
            if (s.avail_in == 0 && left) {
                const size_t n = size_t(std::min<uint64_t>(left, kIn));
                if (std::fread(in.data(), 1, n, f.f) != n) return false;
                left -= n;
                s.next_in = in.data();
                s.avail_in = unsigned(n);
            }
            s.next_out = out.data();
            s.avail_out = unsigned(kOut);
            // Never MZ_FINISH: on a first call miniz takes it to mean the whole
            // entry fits in this output, which a small, well packed one does not.
            r = mz_inflate(&s, MZ_NO_FLUSH);
            if (r != MZ_OK && r != MZ_STREAM_END && r != MZ_BUF_ERROR) return false;
            const size_t got = kOut - s.avail_out;
            if (!give(out.data(), got)) return true;
            if (r == MZ_BUF_ERROR && got == 0 && s.avail_in == 0 && !left) return false;  // cut short
        }
    } else if (e.method == 93) {
        std::unique_ptr<ZSTD_DStream, size_t (*)(ZSTD_DStream*)> d(ZSTD_createDStream(), ZSTD_freeDStream);
        if (!d) return false;
        ZSTD_initDStream(d.get());
        ZSTD_inBuffer ib{in.data(), 0, 0};
        size_t r = 1;
        while (true) {
            if (ib.pos == ib.size && left) {
                const size_t n = size_t(std::min<uint64_t>(left, kIn));
                if (std::fread(in.data(), 1, n, f.f) != n) return false;
                left -= n;
                ib = ZSTD_inBuffer{in.data(), n, 0};
            }
            ZSTD_outBuffer ob{out.data(), kOut, 0};
            r = ZSTD_decompressStream(d.get(), &ob, &ib);
            if (ZSTD_isError(r)) return false;
            if (!give(out.data(), ob.pos)) return true;
            // All read, and the output not full: nothing more is held back.
            if (ib.pos == ib.size && !left && ob.pos < ob.size) break;
        }
        if (r != 0) return false;  // a frame cut short
    } else {
        return false;
    }
    return made == e.size && crc == e.crc;
}

std::string hex64(uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}
uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}

}  // namespace

// ------------------------------------------------------------------ api --

bool zipEntries(const std::string& zipPath, std::vector<ZipFileEntry>& out) {
    out.clear();
    std::error_code ec;
    const uint64_t size = fs::file_size(toPath(zipPath), ec);
    if (ec || size < 22) return false;
    File f(openRead(zipPath));
    if (!f.f) return false;
    // The end record, after at most 64 KiB of comment.
    const size_t tailLen = size_t(std::min<uint64_t>(size, 22 + 0xFFFF + 20));
    std::string tail(tailLen, '\0');
    if (!readAt(f.f, size - tailLen, tail.data(), tailLen)) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(tail.data());
    size_t pos = std::string::npos;
    for (int exact = 1; exact >= 0 && pos == std::string::npos; --exact)
        for (size_t i = tailLen - 22 + 1; i-- > 0;) {
            if (rd32(p + i) != 0x06054b50) continue;
            const size_t end = i + 22 + rd16(p + i + 20);
            if (exact ? end == tailLen : end <= tailLen) {
                pos = i;
                break;
            }
        }
    if (pos == std::string::npos) return false;
    uint64_t count = rd16(p + pos + 10), cdSize = rd32(p + pos + 12), cdAt = rd32(p + pos + 16);
    if (count == 0xFFFF || cdSize == 0xFFFFFFFFu || cdAt == 0xFFFFFFFFu) {
        // Zip64: a locator just before the end record, pointing to the 64-bit one.
        unsigned char e[56];
        if (pos < 20 || rd32(p + pos - 20) != 0x07064b50 || !readAt(f.f, rd64(p + pos - 20 + 8), e, sizeof e) || rd32(e) != 0x06064b50)
            return false;
        count = rd64(e + 32);
        cdSize = rd64(e + 40);
        cdAt = rd64(e + 48);
    }
    if (cdAt > size || cdSize > size - cdAt || cdSize > (uint64_t(1) << 31)) return false;
    std::string cd(size_t(cdSize), '\0');
    if (cdSize && !readAt(f.f, cdAt, cd.data(), cd.size())) return false;
    const auto* q = reinterpret_cast<const unsigned char*>(cd.data());
    const size_t n = cd.size();
    size_t i = 0;
    while (i + 46 <= n && rd32(q + i) == 0x02014b50) {
        const size_t nl = rd16(q + i + 28), xl = rd16(q + i + 30), cl = rd16(q + i + 32);
        if (i + 46 + nl + xl + cl > n) return false;
        ZipFileEntry e;
        const uint16_t flags = rd16(q + i + 8);
        e.method = rd16(q + i + 10);
        e.dosTime = uint32_t(rd16(q + i + 14)) << 16 | rd16(q + i + 12);
        e.crc = rd32(q + i + 16);
        uint64_t packed = rd32(q + i + 20), unpacked = rd32(q + i + 24), header = rd32(q + i + 42);
        e.name.assign(reinterpret_cast<const char*>(q + i + 46), nl);
        if (packed == 0xFFFFFFFFu || unpacked == 0xFFFFFFFFu || header == 0xFFFFFFFFu) {
            // Zip64 extra field: the 64-bit values that did not fit, in this order.
            size_t x = i + 46 + nl;
            const size_t xe = x + xl;
            while (x + 4 <= xe) {
                const size_t id = rd16(q + x), sz = rd16(q + x + 2);
                if (x + 4 + sz > xe) break;
                if (id == 1) {
                    size_t y = x + 4;
                    const size_t ye = y + sz;
                    if (unpacked == 0xFFFFFFFFu && y + 8 <= ye) unpacked = rd64(q + y), y += 8;
                    if (packed == 0xFFFFFFFFu && y + 8 <= ye) packed = rd64(q + y), y += 8;
                    if (header == 0xFFFFFFFFu && y + 8 <= ye) header = rd64(q + y), y += 8;
                    break;
                }
                x += 4 + sz;
            }
        }
        e.packed = packed;
        e.size = unpacked;
        e.header = header;
        std::replace(e.name.begin(), e.name.end(), '\\', '/');
        e.dir = !e.name.empty() && e.name.back() == '/';
        i += 46 + nl + xl + cl;
        if (flags & 1) continue;  // encrypted: not a mod's file
        if (e.header >= size || e.packed > size - e.header) continue;
        out.push_back(std::move(e));
    }
    return i == n || (i + 4 <= n && (rd32(q + i) == 0x06064b50 || rd32(q + i) == 0x06054b50));
}

void setMounts(std::vector<Mount> mounts) {
    auto t = std::make_shared<Table>();
    const std::shared_ptr<const Table> old = table();
    // A zip read before, unchanged on the disk, keeps what was read of it.
    std::map<std::string, std::shared_ptr<const ZipIndex>> known;
    for (const MountN& m : old->mounts)
        for (const MountN::Z& z : m.zips)
            if (z.idx) known[z.path] = z.idx;
    for (Mount& m : mounts) {
        MountN n;
        n.folder = norm(m.folder);
        n.folderLower = toLower(n.folder);
        if (n.folder.empty()) continue;
        for (MountZip& z : m.zips) {
            MountN::Z nz;
            nz.path = z.path;
            nz.prefix = z.prefix;
            if (!nz.prefix.empty() && nz.prefix.back() != '/') nz.prefix += '/';
            auto it = known.find(z.path);
            std::error_code ec;
            if (it != known.end() && fs::file_size(toPath(z.path), ec) == it->second->fileSize && !ec &&
                fs::last_write_time(toPath(z.path), ec) == it->second->time && !ec)
                nz.idx = it->second;
            else
                nz.idx = buildIndex(z.path);
            n.zips.push_back(std::move(nz));
        }
        t->mounts.push_back(std::move(n));
    }
    t->given = std::move(mounts);
    std::lock_guard<std::mutex> lk(g_mu);
    g_table = std::move(t);
}

std::vector<Mount> mounts() { return table()->given; }

std::string mountOf(const std::string& path) {
    const auto t = table();
    std::string rel;
    const MountN* m = mountFor(*t, norm(path), rel);
    return m ? m->folder : std::string();
}

bool exists(const std::string& path) {
    Loc l;
    return locate(path, l);
}
bool isFile(const std::string& path) {
    Loc l;
    return locate(path, l) && !l.dir;
}
bool isDir(const std::string& path) {
    Loc l;
    return locate(path, l) && l.dir;
}
bool inZip(const std::string& path) {
    Loc l;
    return locate(path, l) && l.entry;
}

bool entryCrc(const std::string& path, uint64_t& size, uint32_t& crc) {
    Loc l;
    if (!locate(path, l) || !l.entry) return false;
    size = l.entry->size;
    crc = l.entry->crc;
    return true;
}

NoUnpack::NoUnpack() : was_(t_noUnpack) { t_noUnpack = true; }
NoUnpack::~NoUnpack() { t_noUnpack = was_; }

uint64_t cacheMargin(const std::string& dir) {
    std::error_code ec;
    fs::path p = toPath(dir);
    while (!p.empty() && !fs::exists(p, ec)) p = p.parent_path();  // the cache's folder may not be made yet
    const fs::space_info sp = fs::space(p.empty() ? fs::path(".") : p, ec);
    const uint64_t floor = uint64_t(512) << 20;
    return ec || !sp.capacity ? floor : std::max<uint64_t>(floor, uint64_t(sp.capacity) / 20);
}

bool writeTime(const std::string& path, fs::file_time_type& t) {
    Loc l;
    if (!locate(path, l)) return false;
    std::error_code ec;
    if (!l.entry) {
        t = fs::last_write_time(toPath(path), ec);
        return !ec;
    }
    // MS-DOS time, in steps of 2 s, taken as UTC (the order of a zip's files is what counts).
    const uint32_t d = l.entry->dos >> 16, tm = l.entry->dos & 0xFFFF;
    int y = 1980 + int(d >> 9);
    const unsigned m = std::clamp<unsigned>((d >> 5) & 15, 1, 12), day = std::clamp<unsigned>(d & 31, 1, 31);
    y -= m <= 2;  // days from 1970-01-01 (H. Hinnant's days_from_civil)
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = int64_t(era) * 146097 + int64_t(doe) - 719468;
    const int64_t secs = days * 86400 + int64_t(tm >> 11) * 3600 + int64_t((tm >> 5) & 63) * 60 + int64_t(tm & 31) * 2;
    const auto sys = std::chrono::system_clock::time_point(std::chrono::seconds(secs));
    t = fs::file_time_type::clock::now() +
        std::chrono::duration_cast<fs::file_time_type::duration>(sys - std::chrono::system_clock::now());
    return true;
}

bool fileSize(const std::string& path, uint64_t& size) {
    Loc l;
    if (!locate(path, l) || l.dir) return false;
    if (l.entry) {
        size = l.entry->size;
        return true;
    }
    std::error_code ec;
    size = fs::file_size(toPath(path), ec);
    return !ec;
}

std::vector<Entry> list(const std::string& dir) {
    std::map<std::string, Entry> out;
    std::error_code ec;
    for (fs::directory_iterator it(toPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        Entry e;
        e.name = pathStr(it->path().filename());
        e.dir = it->is_directory(e2);
        if (!e.dir) e.size = it->file_size(e2);
        out.emplace(e.name, std::move(e));
    }
    const auto t = table();
    if (!t->mounts.empty()) {
        const std::string np = norm(dir);
        std::string rel;
        if (const MountN* m = mountFor(*t, np, rel)) {
            for (const MountN::Z& z : m->zips) {
                if (!z.idx) continue;
                const std::string want = z.prefix + rel;
                const std::string d = want.empty() ? std::string() : z.idx->dir(want);
                if (!want.empty() && d.empty()) continue;
                auto it = z.idx->kids.find(d);
                if (it == z.idx->kids.end()) continue;
                for (const auto& [name, isDir] : it->second) {
                    if (out.count(name)) continue;
                    Entry e;
                    e.name = name;
                    e.dir = isDir;
                    if (!isDir)
                        if (const ZEntry* f = z.idx->file(d + name)) e.size = f->size;
                    out.emplace(name, std::move(e));
                }
            }
        }
        // The mods mounted in this folder (mods/ lists them even when the disk has no such folder).
        for (const MountN& m : t->mounts) {
            const size_t cut = m.folder.find_last_of('/');
            if (cut == std::string::npos || m.folder.compare(0, cut, np) != 0 || cut != np.size()) continue;
            Entry e;
            e.name = m.folder.substr(cut + 1);
            e.dir = true;
            out.emplace(e.name, std::move(e));
        }
    }
    std::vector<Entry> v;
    v.reserve(out.size());
    for (auto& [n, e] : out) v.push_back(std::move(e));
    return v;
}

bool read(const std::string& path, std::string& out, uint64_t limit) {
    out.clear();
    Loc l;
    if (!locate(path, l) || l.dir) return false;
    if (l.entry) return readEntry(l.zipPath, *l.entry, out, limit);
    std::error_code ec;
    const uint64_t size = fs::file_size(toPath(path), ec);
    if (ec || size > limit || size > uint64_t(SIZE_MAX / 2)) return false;
    File f(openRead(path));
    if (!f.f) return false;
    out.resize(size_t(size));
    const size_t got = out.empty() ? 0 : std::fread(out.data(), 1, out.size(), f.f);
    out.resize(got);
    return true;
}

bool readHead(const std::string& path, std::string& out, size_t n) {
    out.clear();
    Loc l;
    if (!locate(path, l) || l.dir) return false;
    if (!l.entry) {
        File f(openRead(path));
        if (!f.f) return false;
        out.resize(n);
        out.resize(n ? std::fread(out.data(), 1, n, f.f) : 0);
        return true;
    }
    if (l.entry->size <= n) return readEntry(l.zipPath, *l.entry, out, UINT64_MAX);
    bool stopped = false;
    const bool ok = streamEntry(
        l.zipPath, *l.entry,
        [&](const char* p, size_t k) {
            out.append(p, std::min(k, n - out.size()));
            return out.size() < n;
        },
        stopped);
    return ok && out.size() == n;
}

bool readEnds(const std::string& path, size_t headN, size_t tailN, std::string& head, std::string& tail) {
    head.clear();
    tail.clear();
    Loc l;
    if (!locate(path, l) || l.dir) return false;
    if (!l.entry) {
        File f(openRead(path));
        if (!f.f) return false;
        head.resize(headN);
        head.resize(headN ? std::fread(head.data(), 1, headN, f.f) : 0);
        std::error_code ec;
        const uint64_t size = fs::file_size(toPath(path), ec);
        if (!ec && head.size() == headN && size > headN && tailN) {
            const uint64_t n = std::min<uint64_t>(size - headN, tailN);
            tail.resize(size_t(n));
            if (!readAt(f.f, size - n, tail.data(), tail.size())) tail.clear();
        }
        return true;
    }
    const uint64_t size = l.entry->size;
    if (l.entry->method == 0 && l.entry->packed == size) {  // stored: its ends read where they are
        File f(openRead(l.zipPath));
        uint64_t at = 0;
        if (!f.f || !dataAt(f.f, *l.entry, at)) return false;
        head.resize(size_t(std::min<uint64_t>(size, headN)));
        if (!head.empty() && !readAt(f.f, at, head.data(), head.size())) return false;
        if (size > headN && tailN) {
            const uint64_t n = std::min<uint64_t>(size - headN, tailN);
            tail.resize(size_t(n));
            if (!readAt(f.f, at + size - n, tail.data(), tail.size())) return false;
        }
        return true;
    }
    if (size <= uint64_t(headN) + tailN + (1 << 20)) {  // small: all of it
        std::string all;
        if (!readEntry(l.zipPath, *l.entry, all, UINT64_MAX)) return false;
        head = all.substr(0, std::min(all.size(), headN));
        if (all.size() > headN) tail = all.substr(all.size() - std::min(all.size() - headN, tailN));
        return true;
    }
    // Bigger: once through, keeping the head and a window that ends where the entry does.
    const uint64_t tailWant = std::min<uint64_t>(size - headN, tailN);
    std::string ring;
    uint64_t seen = 0;
    bool stopped = false;
    if (!streamEntry(
            l.zipPath, *l.entry,
            [&](const char* p, size_t k) {
                const size_t h = head.size() < headN ? std::min(k, headN - head.size()) : 0;
                head.append(p, h);
                seen += k;
                const uint64_t from = size - tailWant;  // where the tail starts in the entry
                const uint64_t partAt = seen - k;
                if (seen > from) {
                    const size_t skip = partAt < from ? size_t(from - partAt) : 0;
                    ring.append(p + skip, k - skip);
                }
                return true;
            },
            stopped))
        return false;
    tail = std::move(ring);
    return true;
}

bool slice(const std::string& path, Slice& out) {
    out = Slice{};
    Loc l;
    if (!locate(path, l) || l.dir) return false;
    if (!l.entry) {
        std::error_code ec;
        out.file = path;
        out.size = fs::file_size(toPath(path), ec);
        return !ec;
    }
    if (l.entry->method != 0 || l.entry->packed != l.entry->size) return false;
    File f(openRead(l.zipPath));
    uint64_t at = 0;
    if (!f.f || !dataAt(f.f, *l.entry, at)) return false;
    out.file = l.zipPath;
    out.offset = at;
    out.size = l.entry->size;
    return true;
}

void setCacheDir(const std::string& dir, uint64_t budget) {
    std::error_code ec;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (dir == g_cacheDir) return;  // set again (after an install): pruned already
    }
    // Pruned while nothing is being unpacked into it (localPath holds this too).
    std::lock_guard<std::mutex> ex(g_extractMu);
    if (!dir.empty() && fs::is_directory(toPath(dir), ec)) {
        struct Kept {
            fs::file_time_type at;
            uint64_t size;
            fs::path path;
        };
        std::vector<Kept> kept;
        uint64_t total = 0;
        for (fs::recursive_directory_iterator it(toPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            if (pathStr(it->path().extension()) == ".part") {  // one cut short (the game closed while it was made)
                fs::remove(it->path(), e2);
                continue;
            }
            Kept k{it->last_write_time(e2), it->file_size(e2), it->path()};
            total += k.size;
            kept.push_back(std::move(k));
        }
        std::sort(kept.begin(), kept.end(), [](const Kept& a, const Kept& b) { return a.at < b.at; });
        // A disk short of room (a phone's storage filled by the mods): what
        // the cache keeps leaves cacheMargin() free, whatever the budget.
        const fs::space_info sp = fs::space(toPath(dir), ec);
        const uint64_t margin = cacheMargin(dir);
        if (!ec && sp.capacity && uint64_t(sp.available) < margin) {
            const uint64_t shortBy = margin - uint64_t(sp.available);
            budget = std::min(budget, total > shortBy ? total - shortBy : 0);
        }
        ec.clear();
        for (const Kept& k : kept) {
            if (total <= budget) break;
            std::error_code e2;
            if (fs::remove(k.path, e2)) total -= k.size;
            fs::remove(k.path.parent_path(), e2);  // its folder, when nothing else is in it
        }
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_cacheDir = dir;
}

std::string localPath(const std::string& path, std::string* err) {
    Loc l;
    if (!locate(path, l) || !l.entry) return path;
    std::string cache;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        cache = g_cacheDir;
    }
    std::error_code ec;
    if (cache.empty()) cache = pathStr(fs::temp_directory_path(ec) / "pulseforge-mods");
    const ZEntry& e = *l.entry;
    const std::string name = norm(path).substr(norm(path).find_last_of('/') + 1);
    const fs::path dir = toPath(cache) / toPath(hex64(fnv1a(l.zipPath + '\n' + std::to_string(e.header) + '\n' + std::to_string(e.crc))));
    const fs::path dst = dir / toPath(name);
    std::lock_guard<std::mutex> lk(g_extractMu);
    if (fs::is_regular_file(dst, ec) && fs::file_size(dst, ec) == e.size && !ec) {
        fs::last_write_time(dst, fs::file_time_type::clock::now(), ec);  // used: kept the longest
        return pathStr(dst);
    }
    if (t_noUnpack) {  // looking for songs (NoUnpack): never a whole entry written out
        if (err) *err = name + ": not unpacked while looking for songs";
        return "";
    }
    fs::create_directories(dir, ec);
    const fs::space_info sp = fs::space(dir, ec);
    if (!ec && uint64_t(sp.available) < e.size + cacheMargin(cache)) {
        if (err) *err = name + ": no room to unpack it out of its zip";
        return "";
    }
    const fs::path part = dir / toPath(name + ".part");
    bool ok = false;
    {
        File o(openWrite(part));
        if (o.f) {
            bool stopped = false;
            ok = streamEntry(
                     l.zipPath, e, [&](const char* p, size_t k) { return std::fwrite(p, 1, k, o.f) == k; }, stopped) &&
                 !stopped;
            ok = ok && std::fflush(o.f) == 0;
        }
    }
    if (ok) fs::rename(part, dst, ec);
    if (!ok || ec) {
        fs::remove(part, ec);
        if (err) *err = name + ": its zip's entry could not be read (damaged?)";
        return "";
    }
    return pathStr(dst);
}

namespace {

// A stored entry's bytes in its zip, read through a buffer of 1 MiB.
class RangeBuf : public std::streambuf {
public:
    RangeBuf(FILE* f, uint64_t base, uint64_t size) : f_(f), base_(base), size_(size), buf_(1 << 20) {}
    ~RangeBuf() override { std::fclose(f_); }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        const uint64_t at = pos_ + uint64_t(egptr() - eback());
        if (!fill(at)) return traits_type::eof();
        return traits_type::to_int_type(*gptr());
    }
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in)) return pos_type(off_type(-1));
        const int64_t cur = int64_t(pos_ + uint64_t(gptr() - eback()));
        const int64_t from = dir == std::ios_base::beg ? 0 : dir == std::ios_base::cur ? cur : int64_t(size_);
        const int64_t to = from + int64_t(off);
        if (to < 0 || uint64_t(to) > size_) return pos_type(off_type(-1));
        if (uint64_t(to) >= pos_ && uint64_t(to) < pos_ + uint64_t(egptr() - eback())) {
            setg(eback(), eback() + (uint64_t(to) - pos_), egptr());
        } else {
            pos_ = uint64_t(to);
            setg(buf_.data(), buf_.data(), buf_.data());  // read when asked
        }
        return pos_type(off_type(to));
    }
    pos_type seekpos(pos_type p, std::ios_base::openmode which) override { return seekoff(off_type(p), std::ios_base::beg, which); }
    std::streamsize xsgetn(char* s, std::streamsize n) override {
        std::streamsize done = 0;
        while (done < n) {
            if (gptr() == egptr() && underflow() == traits_type::eof()) break;
            const std::streamsize k = std::min<std::streamsize>(n - done, egptr() - gptr());
            std::memcpy(s + done, gptr(), size_t(k));
            gbump(int(k));
            done += k;
        }
        return done;
    }

private:
    bool fill(uint64_t at) {
        if (at >= size_) return false;
        const size_t n = size_t(std::min<uint64_t>(buf_.size(), size_ - at));
        if (!readAt(f_, base_ + at, buf_.data(), n)) throw std::runtime_error("cannot read it in its zip");
        pos_ = at;
        setg(buf_.data(), buf_.data(), buf_.data() + n);
        return true;
    }
    FILE* f_;
    uint64_t base_, size_, pos_ = 0;  // pos_: where eback() is in the entry
    std::vector<char> buf_;
};

// An entry unpacked into memory.
class MemBuf : public std::streambuf {
public:
    explicit MemBuf(std::string data) : data_(std::move(data)) { setg(data_.data(), data_.data(), data_.data() + data_.size()); }

protected:
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in)) return pos_type(off_type(-1));
        const off_type from = dir == std::ios_base::beg ? 0 : dir == std::ios_base::cur ? off_type(gptr() - eback()) : off_type(data_.size());
        const off_type to = from + off;
        if (to < 0 || to > off_type(data_.size())) return pos_type(off_type(-1));
        setg(eback(), eback() + to, egptr());
        return pos_type(to);
    }
    pos_type seekpos(pos_type p, std::ios_base::openmode which) override { return seekoff(off_type(p), std::ios_base::beg, which); }

private:
    std::string data_;
};

}  // namespace

Reader::~Reader() {
    if (f_) std::fclose(f_);
}

bool Reader::open(const std::string& path) {
    if (f_) std::fclose(f_);
    f_ = nullptr;
    base_ = size_ = 0;
    mem_.clear();
    inMem_ = false;
    Loc l;
    if (!locate(path, l) || l.dir) return false;
    std::string file = path;
    if (l.entry) {
        const ZEntry& e = *l.entry;
        if (e.method == 0 && e.packed == e.size) {
            f_ = openRead(l.zipPath);
            if (!f_ || !dataAt(f_, e, base_)) return false;
            size_ = e.size;
            return true;
        }
        if (e.size <= (uint64_t(64) << 20)) {
            inMem_ = readEntry(l.zipPath, e, mem_, UINT64_MAX);
            size_ = mem_.size();
            return inMem_;
        }
        file = localPath(path);  // "" while looking for songs (NoUnpack), unless it is in the cache
        if (file.empty()) return false;
    }
    std::error_code ec;
    size_ = fs::file_size(toPath(file), ec);
    if (ec) return false;
    f_ = openRead(file);
    return f_ != nullptr;
}

size_t Reader::readAt(uint64_t pos, void* dst, size_t n) {
    if (pos >= size_) return 0;
    n = size_t(std::min<uint64_t>(n, size_ - pos));
    if (inMem_) {
        std::memcpy(dst, mem_.data() + pos, n);
        return n;
    }
    if (!f_ || !seek64(f_, base_ + pos)) return 0;
    return std::fread(dst, 1, n, f_);
}

std::string openable(const std::string& path) { return inZip(path) ? localPath(path) : path; }

std::unique_ptr<std::streambuf> openStreambuf(const std::string& path) {
    Loc l;
    if (!locate(path, l) || !l.entry) return nullptr;  // on the disk: opened as it is
    const ZEntry& e = *l.entry;
    if (e.method == 0 && e.packed == e.size) {
        FILE* f = openRead(l.zipPath);
        uint64_t at = 0;
        if (!f || !dataAt(f, e, at)) {
            if (f) std::fclose(f);
            throw std::runtime_error("cannot read it in its zip");
        }
        return std::make_unique<RangeBuf>(f, at, e.size);
    }
    if (e.size <= (uint64_t(256) << 20)) {
        std::string data;
        if (!readEntry(l.zipPath, e, data, UINT64_MAX)) throw std::runtime_error("its zip's entry could not be read (damaged?)");
        return std::make_unique<MemBuf>(std::move(data));
    }
    std::string why;
    const std::string local = localPath(path, &why);
    if (local.empty()) throw std::runtime_error(why);
    auto fb = std::make_unique<std::filebuf>();
    if (!fb->open(toPath(local), std::ios::in | std::ios::binary)) throw std::runtime_error("cannot open it");
    return fb;
}

}  // namespace gh::vfs
