#include "zst_file.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <condition_variable>
#include <cstring>
#include <iterator>
#include <deque>
#include <filesystem>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

#include "common.hpp"
#include "vfs.hpp"
#define ZSTD_STATIC_LINKING_ONLY  // a frame unpacked a block at a time (Shared::decode): the game's own zstd
#include "zstd.h"

// Sixteen bytes compared at once (findBlockMagic) where every processor of
// the build has it: x86-64 (and 32-bit x86 built for SSE2), 64-bit ARM.
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define GH_ZST_SSE2 1
#include <emmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#define GH_ZST_NEON 1
#include <arm_neon.h>
#endif

namespace gh::zst {

namespace {

namespace fs = std::filesystem;
fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

FILE* openFile(const std::string& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(u8path(path).wstring().c_str(), m.c_str());  // names in any alphabet
#else
    return std::fopen(path.c_str(), mode);
#endif
}

bool seekTo(FILE* f, int64_t off, int whence) {
#if defined(_WIN32)
    return _fseeki64(f, (long long)off, whence) == 0;
#else
    return fseeko(f, off_t(off), whence) == 0;
#endif
}

uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

struct Closer {
    void operator()(FILE* f) const { std::fclose(f); }
};

// Where a chart's bytes are (2.9.1): the file itself, or the zip of a mod
// read inside its zips (vfs.hpp) that holds it stored, from `base` on - a
// .ghx.zst is stored in its zip, so it is read there, nothing copied. One
// deflated in its zip is unpacked into the mods' cache first.
struct Where {
    std::string file;
    uint64_t base = 0, size = 0;
    fs::file_time_type time{};
};
bool whereIs(const std::string& path, Where& w, std::string& err) {
    w = Where{};
    std::error_code ec;
    vfs::Slice sl;
    if (vfs::inZip(path)) {
        if (vfs::slice(path, sl)) {
            w.file = sl.file;
            w.base = sl.offset;
            w.size = sl.size;
        } else {
            std::string why;
            w.file = vfs::localPath(path, &why);
            if (w.file.empty()) {
                err = why.empty() ? "cannot open it" : why;
                return false;
            }
            w.size = fs::file_size(u8path(w.file), ec);
        }
    } else {
        w.file = path;
        w.size = fs::file_size(u8path(path), ec);
    }
    if (!ec) w.time = fs::last_write_time(u8path(w.file), ec);
    if (ec) {
        err = "cannot open it";
        return false;
    }
    return true;
}
struct DStreamFree {
    void operator()(ZSTD_DStream* d) const { ZSTD_freeDStream(d); }
};

constexpr uint32_t kSkippableSeekTable = 0x184D2A5E;  // the seek table's skippable frame
constexpr uint32_t kSeekableMagic = 0x8F92EAB1;       // the file's last four bytes
constexpr uint64_t kStep = 64ull << 20;               // progress, every so many bytes unpacked
constexpr uint64_t kMaxFrame = 1ull << 30;            // the seekable format's own limit (1 GiB unpacked)
constexpr uint64_t kMaxFrames = 1ull << 24;           // 16M frames: an exabyte of 64 MiB ones
constexpr uint64_t kPlainMax = 256ull << 20;          // a .zst without seek table, read whole to find its frames
// The threads that unpack frames ahead of a reader in order: one per core
// besides the reader's, three at most (four were slower: memory, not the
// cores, holds them back), each a frame ahead.
unsigned aheadThreads() {
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    return std::clamp(hw > 1 ? hw - 1 : 1u, 1u, 3u);
}

// Where each frame starts, packed and unpacked: frames + 1 entries, the last
// the ends.
struct Table {
    std::vector<uint64_t> packedAt{0}, rawAt{0};
    uint64_t biggest = 0;  // the largest frame, unpacked
    bool add(uint64_t packed, uint64_t raw, std::string& err) {
        if (raw > kMaxFrame) {
            err = "frames too big to read in place (" + std::to_string(raw >> 20) + " MiB; unpack it first)";
            return false;
        }
        if (packed > kMaxFrame + (kMaxFrame >> 7) + (1u << 20) || rawAt.back() + raw < rawAt.back()) {
            err = "a damaged seek table";
            return false;
        }
        packedAt.push_back(packedAt.back() + packed);
        rawAt.push_back(rawAt.back() + raw);
        biggest = std::max(biggest, raw);
        return true;
    }
};

// The seek table at the end of f (fileSize bytes). False with err empty: no
// seek table there (a plain .zst).
bool readSeekTable(FILE* f, uint64_t base, uint64_t fileSize, Table& t, std::string& err) {
    unsigned char foot[9];
    if (fileSize < 17 || !seekTo(f, int64_t(base + fileSize) - 9, SEEK_SET) || std::fread(foot, 1, 9, f) != 9) return false;
    if (le32(foot + 5) != kSeekableMagic) return false;
    const uint32_t frames = le32(foot);
    const unsigned desc = foot[4];
    if (desc & 0x7C) {  // reserved bits
        err = "a seek table of a kind this game does not know";
        return false;
    }
    if (frames > kMaxFrames) {
        err = "too many frames (" + std::to_string(frames) + ")";
        return false;
    }
    const uint64_t each = (desc & 0x80) ? 12 : 8;
    const uint64_t tableBytes = uint64_t(frames) * each + 9;
    if (tableBytes + 8 > fileSize) {
        err = "a damaged seek table";
        return false;
    }
    unsigned char head[8];
    if (!seekTo(f, int64_t(base + fileSize - tableBytes - 8), SEEK_SET) || std::fread(head, 1, 8, f) != 8 ||
        le32(head) != kSkippableSeekTable || le32(head + 4) != tableBytes) {
        err = "a damaged seek table";
        return false;
    }
    t = Table{};
    t.packedAt.reserve(size_t(frames) + 1);
    t.rawAt.reserve(size_t(frames) + 1);
    std::vector<unsigned char> buf(size_t(each) * 4096);
    for (uint32_t done = 0; done < frames;) {
        const uint32_t n = std::min<uint32_t>(frames - done, 4096);
        if (std::fread(buf.data(), size_t(each), n, f) != n) {
            err = "a damaged seek table";
            return false;
        }
        for (uint32_t i = 0; i < n; ++i)
            if (!t.add(le32(&buf[size_t(i * each)]), le32(&buf[size_t(i * each + 4)]), err)) return false;
        done += n;
    }
    // The frames, then the table: nothing else in the file.
    if (t.packedAt.back() + tableBytes + 8 != fileSize) {
        err = "a seek table that does not match its frames";
        return false;
    }
    return true;
}

// What a frame that does not say its size unpacks to (zstd reading a pipe or
// --no-content-size, 7-Zip's and other tools' .zst): learnt by unpacking it
// once, nothing kept.
bool measureFrame(const char* src, size_t packed, unsigned long long& raw, std::string& err) {
    std::unique_ptr<ZSTD_DStream, DStreamFree> ds(ZSTD_createDStream());
    if (!ds || ZSTD_isError(ZSTD_initDStream(ds.get()))) {
        err = "out of memory";
        return false;
    }
    std::vector<char> scratch(ZSTD_DStreamOutSize());
    ZSTD_inBuffer in{src, packed, 0};
    raw = 0;
    for (;;) {
        ZSTD_outBuffer out{scratch.data(), scratch.size(), 0};
        const size_t left = ZSTD_decompressStream(ds.get(), &out, &in);
        if (ZSTD_isError(left)) {
            err = std::string("damaged (") + ZSTD_getErrorName(left) + ")";
            return false;
        }
        raw += out.pos;
        if (left == 0 || raw > kMaxFrame) return true;  // whole, or past what Table takes
        if (in.pos == in.size && out.pos < out.size) {
            err = "damaged (a frame cut short)";
            return false;
        }
    }
}

// A .zst without a seek table: its frames found one by one, skippable ones
// left out.
bool findFrames(FILE* f, uint64_t base, uint64_t fileSize, Table& t, std::string& err) {
    if (fileSize > kPlainMax) {
        err = "not in zstd's seekable format and too big to read in place (unpack it first, or pack it in frames)";
        return false;
    }
    std::vector<char> all(static_cast<size_t>(fileSize));
    if (!seekTo(f, int64_t(base), SEEK_SET) || (fileSize && std::fread(all.data(), 1, all.size(), f) != all.size())) {
        err = "cannot read it";
        return false;
    }
    t = Table{};
    size_t at = 0;
    while (at < all.size()) {
        const size_t packed = ZSTD_findFrameCompressedSize(all.data() + at, all.size() - at);
        if (ZSTD_isError(packed) || packed == 0) {
            err = at ? "damaged (a frame cut short)" : "not Zstandard";
            return false;
        }
        unsigned long long raw = ZSTD_getFrameContentSize(all.data() + at, all.size() - at);
        const bool skippable = all.size() - at >= 4 && (le32(reinterpret_cast<const unsigned char*>(all.data() + at)) & 0xFFFFFFF0u) == 0x184D2A50u;
        if (skippable) {  // between frames, nothing it unpacks to: counted in the next frame's start
            t.packedAt.back() += packed;
        } else {
            if (raw == ZSTD_CONTENTSIZE_ERROR) {
                err = "damaged (a frame's header)";
                return false;
            }
            if (raw == ZSTD_CONTENTSIZE_UNKNOWN && !measureFrame(all.data() + at, packed, raw, err)) return false;
            if (!t.add(packed, raw, err)) return false;
        }
        at += packed;
    }
    if (t.rawAt.size() < 2) {
        err = "it is empty";
        return false;
    }
    return true;
}

uint64_t ramBytes() {
#if defined(_WIN32)
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    return GlobalMemoryStatusEx(&ms) ? uint64_t(ms.ullTotalPhys) : 0;
#elif defined(__APPLE__)
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    return sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 ? mem : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    return pages > 0 && page > 0 ? uint64_t(pages) * uint64_t(page) : 0;
#endif
}

// Frames unpacked and kept, between them: a sixteenth of the memory, 128 to
// 384 MiB (six frames of 64 MiB), never fewer than three frames.
size_t framesKept(uint64_t biggest) {
    const uint64_t ram = ramBytes();
    const uint64_t budget = ram ? std::clamp<uint64_t>(ram / 16, 128ull << 20, 384ull << 20) : (256ull << 20);
    return size_t(std::clamp<uint64_t>(biggest ? budget / biggest : 64, 3, 64));
}

ZSTD_DCtx* threadDecoder() {
    struct Holder {
        ZSTD_DCtx* d = ZSTD_createDCtx();
        ~Holder() { ZSTD_freeDCtx(d); }
    };
    thread_local Holder h;
    return h.d;
}

// Bytes [begin, end) of a frame, each the same as the one `period` before it.
struct Repeat {
    uint32_t begin, end, period;  // frames are 1 GiB at most (kMaxFrame)
};

// How a reader has its frames unpacked.
struct How {
    bool knownRight = false;  // a file checked before, the same bytes since: frames' checksums not computed again
    bool repeats = false;     // each frame's repeats found as it is unpacked (findRepeats)
};

// The unpacked frames' memory, given again to the next frames of the same
// file (issue #228): each frame of 64 MiB was a new mapping of the system's
// otherwise, its pages faulted in one by one - for a chart of 85 GB
// unpacked, 20 of its 46 seconds.
struct Buffers {
    std::mutex lock;
    std::vector<std::pair<std::unique_ptr<char[]>, size_t>> free;  // (memory, its size)
    static constexpr size_t kKept = 2;  // one freed as the next is unpacked
    std::unique_ptr<char[]> take(size_t n, size_t& cap) {
        std::lock_guard<std::mutex> l(lock);
        for (size_t i = 0; i < free.size(); ++i)
            if (free[i].second >= n && free[i].second - n <= n / 4) {
                std::unique_ptr<char[]> p = std::move(free[i].first);
                cap = free[i].second;
                free.erase(free.begin() + std::ptrdiff_t(i));
                return p;
            }
        cap = n;
        return std::unique_ptr<char[]>(new char[n]);
    }
    void give(std::unique_ptr<char[]> p, size_t cap) {
        std::lock_guard<std::mutex> l(lock);
        if (free.size() < kKept) free.emplace_back(std::move(p), cap);
    }
};

// The first byte at which a and b differ, n when none of their first n does.
size_t sameFor(const char* a, const char* b, size_t n) {
    size_t i = 0;
    for (constexpr size_t kStep = 4096; n - i >= kStep && std::memcmp(a + i, b + i, kStep) == 0;) i += kStep;
    while (n - i >= 64 && std::memcmp(a + i, b + i, 64) == 0) i += 64;
    while (i < n && a[i] == b[i]) ++i;
    return i;
}

// Where the next "BLK1" (a GHX block's header) is in d[from, n), n when none:
// sixteen bytes at a time where the processor compares so many at once.
size_t findBlockMagic(const char* d, size_t from, size_t n) {
    if (n < 4 || from > n - 4) return n;
    const size_t last = n - 4;  // the last place it can start
    size_t i = from;
#if defined(GH_ZST_SSE2)
    const __m128i b = _mm_set1_epi8('B'), l = _mm_set1_epi8('L'), k = _mm_set1_epi8('K'), one = _mm_set1_epi8('1');
    for (; last - i >= 16 + 3; i += 16) {  // the 16 places i..i+15, each with its next 3 bytes there
        const __m128i m = _mm_and_si128(
            _mm_and_si128(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(d + i)), b),
                          _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(d + i + 1)), l)),
            _mm_and_si128(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(d + i + 2)), k),
                          _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(d + i + 3)), one)));
        if (const unsigned bits = unsigned(_mm_movemask_epi8(m))) {
#if defined(_MSC_VER) && !defined(__clang__)
            unsigned long at;
            _BitScanForward(&at, bits);
            return i + at;
#else
            return i + unsigned(__builtin_ctz(bits));
#endif
        }
    }
#elif defined(GH_ZST_NEON)
    const uint8x16_t b = vdupq_n_u8('B'), l = vdupq_n_u8('L'), k = vdupq_n_u8('K'), one = vdupq_n_u8('1');
    for (; last - i >= 16 + 3; i += 16) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(d + i);
        const uint8x16_t m = vandq_u8(vandq_u8(vceqq_u8(vld1q_u8(p), b), vceqq_u8(vld1q_u8(p + 1), l)),
                                      vandq_u8(vceqq_u8(vld1q_u8(p + 2), k), vceqq_u8(vld1q_u8(p + 3), one)));
        if (vmaxvq_u8(m)) break;  // in these 16: found below
    }
#endif
    for (; i <= last; ++i) {
        const void* hit = std::memchr(d + i, 'B', last - i + 1);
        if (!hit) return n;
        i = size_t(static_cast<const char*>(hit) - d);
        if (std::memcmp(d + i, "BLK1", 4) == 0) return i;
    }
    return n;
}

// Where a frame's bytes are those `period` bytes before them, for a GHX
// block's length (its header found in the frame, its payload's size 16
// bytes in): a long run of one record is the same block again and again,
// which the reader of long runs (ghx_listed.cpp) goes past at once - each
// block the same bytes as the one before it, so the same notes, each counted.
// Fed the frame as it is unpacked, a zstd block (128 KiB) at a time: each
// compared while it is in the core's cache still.
class RepeatFinder {
public:
    RepeatFinder(const char* d, size_t n) : d_(d), n_(n) {}
    void feed(size_t avail) {  // the frame's bytes [0, avail) are there
        for (;;) {
            if (period_) {  // in a repeat: on as far as the bytes go
                pos_ += sameFor(d_ + pos_, d_ + (pos_ - period_), avail - pos_);
                if (pos_ == avail && avail < n_) return;  // the next bytes may go on with it
                if (pos_ - start_ >= 2 * period_ && pos_ - start_ >= kMin) {
                    out_.push_back({uint32_t(start_), uint32_t(pos_), uint32_t(period_)});
                    from_ = pos_ - period_ + 1;  // the next block starts in the last period's bytes
                } else {
                    from_ = start_ - period_ + 1;
                }
                period_ = 0;
                continue;
            }
            const size_t x = findBlockMagic(d_, from_, avail);
            if (avail - x < kHeader) {  // none, or its header not all there yet
                from_ = x < avail ? x : std::max(from_, avail >= 3 ? avail - 3 : size_t(0));
                return;
            }
            const uint64_t period = kHeader + le32(reinterpret_cast<const unsigned char*>(d_ + x + 16));
            if (period > (n_ - x) / 2) {
                from_ = x + 1;
                continue;
            }
            if (x + period >= avail) {  // what it is compared with not there yet
                from_ = x;
                if (avail < n_) return;
                from_ = x + 1;
                continue;
            }
            period_ = size_t(period);
            start_ = pos_ = x + period_;
        }
    }
    std::vector<Repeat> finish() {
        feed(n_);
        return std::move(out_);
    }

private:
    static constexpr size_t kHeader = 52, kMin = 1024;  // shorter ones are read block by block
    const char* d_;
    size_t n_, from_ = 0;            // the frame, where to look for the next header
    size_t period_ = 0, start_ = 0, pos_ = 0;  // a repeat being followed: its period, start, how far it is so far
    std::vector<Repeat> out_;
};

std::vector<Repeat> findRepeats(const char* d, size_t n) { return RepeatFinder(d, n).finish(); }

struct Frame {
    std::unique_ptr<char[]> data;
    size_t size = 0, cap = 0;
    bool checked = true;  // its checksum checked (false: unpacked for a reader that knows the file right)
    std::weak_ptr<Buffers> home;  // its file's, while it is open
    Frame() = default;
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    ~Frame() {
        if (auto b = home.lock(); b && data) b->give(std::move(data), cap);
    }
    // Its repeats (findRepeats), found once: by the thread that unpacked it
    // when its reader asked for them, else the first time they are asked for.
    const std::vector<Repeat>& repeats() const {
        std::call_once(repeatsOnce_, [this] { repeats_ = findRepeats(data.get(), size); });
        return repeats_;
    }
    void setRepeats(std::vector<Repeat> r) const {  // found as it was unpacked
        std::call_once(repeatsOnce_, [&] { repeats_ = std::move(r); });
    }

private:
    mutable std::once_flag repeatsOnce_;
    mutable std::vector<Repeat> repeats_;
};
using FramePtr = std::shared_ptr<const Frame>;

// One file, open once for every File on it: its table and the frames
// unpacked lately.
struct Shared : std::enable_shared_from_this<Shared> {
    std::string path;
    uint64_t base = 0, fileSize = 0;  // its bytes in `file`: a zip's entry starts further in
    fs::file_time_type mtime{};
    Table table;
    size_t keep = 3;
    std::mutex fileLock;
    std::unique_ptr<FILE, Closer> file;  // under fileLock
    std::mutex lock;
    struct Entry {
        std::shared_future<FramePtr> frame;
        bool unchecked = false;  // its checksum not checked: for readers that know the file right only
    };
    std::unordered_map<size_t, Entry> cache;  // under lock
    std::list<size_t> recent;                                        // most recent first
    std::unordered_map<size_t, std::list<size_t>::iterator> where;
    std::shared_ptr<Buffers> buffers = std::make_shared<Buffers>();  // the frames' memory, while it is open

    size_t frames() const { return table.rawAt.size() - 1; }
    size_t frameOf(uint64_t at) const {
        return size_t(std::upper_bound(table.rawAt.begin(), table.rawAt.end(), at) - table.rawAt.begin()) - 1;
    }
    void touch(size_t k) {  // under lock
        auto w = where.find(k);
        if (w != where.end()) recent.erase(w->second);
        recent.push_front(k);
        where[k] = recent.begin();
    }
    void forget(size_t k) {  // under lock
        auto w = where.find(k);
        if (w != where.end()) {
            recent.erase(w->second);
            where.erase(w);
        }
        cache.erase(k);
    }
    void trim() {  // under lock: the least recent go (a File reading one keeps it)
        while (cache.size() > keep && !recent.empty()) forget(recent.back());
    }

    FramePtr decode(size_t k, How how) {
        const uint64_t packedBytes = table.packedAt[k + 1] - table.packedAt[k];
        const uint64_t rawBytes = table.rawAt[k + 1] - table.rawAt[k];
        thread_local std::vector<char> packed;  // each thread's, kept for its next frame
        packed.resize(size_t(packedBytes) + 1);
        {
            std::lock_guard<std::mutex> l(fileLock);
            if (!seekTo(file.get(), int64_t(base + table.packedAt[k]), SEEK_SET) ||
                std::fread(packed.data(), 1, size_t(packedBytes), file.get()) != packedBytes)
                throw std::runtime_error("cannot read frame " + std::to_string(k + 1) + " of it");
        }
        if (packed.capacity() > (size_t(256) << 20) && packedBytes < (uint64_t(64) << 20)) {
            std::vector<char> smaller(packed.begin(), packed.begin() + std::ptrdiff_t(packedBytes + 1));
            packed.swap(smaller);  // not a frame of a gigabyte's memory kept by a thread for ever
        }
        auto fr = std::make_shared<Frame>();
        fr->data = buffers->take(size_t(rawBytes) + 1, fr->cap);
        fr->home = buffers;
        fr->size = size_t(rawBytes);
        ZSTD_DCtx* d = threadDecoder();
        if (!d) throw std::runtime_error("out of memory");
        // A file known right: the frame's checksum (a third of the unpacking's
        // time) not computed again - every byte the same as when it was checked.
        ZSTD_DCtx_setParameter(d, ZSTD_d_forceIgnoreChecksum, how.knownRight ? ZSTD_d_ignoreChecksum : ZSTD_d_validateChecksum);
        size_t got = 0;
        std::string bad;  // why it cannot be unpacked
        if (how.repeats) {  // a zstd block at a time, its repeats found as it comes
            RepeatFinder finder(fr->data.get(), fr->size);
            size_t r = ZSTD_decompressBegin(d), at = 0;
            while (!ZSTD_isError(r)) {
                const size_t want = ZSTD_nextSrcSizeToDecompress(d);
                if (!want) break;
                if (want > packedBytes - at) {
                    bad = "cut short";
                    break;
                }
                r = ZSTD_decompressContinue(d, fr->data.get() + got, fr->size - got, packed.data() + at, want);
                if (ZSTD_isError(r)) break;
                at += want;
                got += r;
                if (r) finder.feed(got);
            }
            if (ZSTD_isError(r)) bad = ZSTD_getErrorName(r);
            else if (bad.empty() && at != packedBytes) bad = "bytes after its end";
            if (bad.empty()) fr->setRepeats(finder.finish());
        } else {
            got = ZSTD_decompressDCtx(d, fr->data.get(), fr->size, packed.data(), size_t(packedBytes));
            if (ZSTD_isError(got)) bad = ZSTD_getErrorName(got);
        }
        if (!bad.empty()) throw std::runtime_error("frame " + std::to_string(k + 1) + " of it is damaged (" + bad + ")");
        if (got != rawBytes)
            throw std::runtime_error("frame " + std::to_string(k + 1) + " of it unpacks to " + std::to_string(got) +
                                     " bytes, its seek table says " + std::to_string(rawBytes));
        fr->checked = !how.knownRight;
        return fr;
    }

    bool has(size_t k) {  // frame k unpacked, or being unpacked
        std::lock_guard<std::mutex> l(lock);
        return cache.count(k) != 0;
    }

    // The first `want` bytes of frame k into out, unpacked a zstd block at a
    // time as far as they go and no further (File::peekStart): false when
    // they cannot be (damaged: decode() says why when it is asked).
    bool decodeStart(size_t k, size_t want, std::vector<char>& out) {
        const uint64_t packedBytes = table.packedAt[k + 1] - table.packedAt[k];
        std::vector<char> in;
        size_t have = 0;  // the frame's first `have` packed bytes in `in`
        auto upTo = [&](size_t need) {
            if (need <= have) return true;
            if (need > packedBytes) return false;
            const size_t to = size_t(std::min<uint64_t>(packedBytes, std::max(need, std::max(have * 2, size_t(64) << 10))));
            in.resize(to);
            std::lock_guard<std::mutex> l(fileLock);
            if (!seekTo(file.get(), int64_t(base + table.packedAt[k] + have), SEEK_SET) ||
                std::fread(in.data() + have, 1, to - have, file.get()) != to - have)
                return false;
            have = to;
            return true;
        };
        out.resize(want + ZSTD_BLOCKSIZE_MAX);  // a block unpacks to ZSTD_BLOCKSIZE_MAX at most
        ZSTD_DCtx* d = threadDecoder();
        if (!d) return false;
        size_t r = ZSTD_decompressBegin(d), at = 0, got = 0;
        while (!ZSTD_isError(r) && got < want) {
            const size_t next = ZSTD_nextSrcSizeToDecompress(d);
            if (!next || !upTo(at + next)) return false;
            r = ZSTD_decompressContinue(d, out.data() + got, out.size() - got, in.data() + at, next);
            if (ZSTD_isError(r)) return false;
            at += next;
            got += r;
        }
        return !ZSTD_isError(r) && got >= want;
    }

    // Frame k, unpacked here or by whoever asked for it first (unpacked
    // again with its checksum checked for a reader that does not know the
    // file right, when it was not).
    std::shared_future<FramePtr> get(size_t k, How how) {
        std::promise<FramePtr> mine;
        std::shared_future<FramePtr> fut;
        {
            std::lock_guard<std::mutex> l(lock);
            auto it = cache.find(k);
            if (it != cache.end() && (how.knownRight || !it->second.unchecked)) {
                touch(k);
                return it->second.frame;
            }
            fut = mine.get_future().share();
            cache[k] = Entry{fut, how.knownRight};
            touch(k);
            trim();
        }
        try {
            mine.set_value(decode(k, how));
        } catch (...) {
            {
                std::lock_guard<std::mutex> l(lock);
                forget(k);
            }
            mine.set_exception(std::current_exception());
        }
        return fut;
    }

    void ahead(size_t k, How how);
};

// The threads that unpack frames ahead of a reader (aheadThreads), for the
// life of the game.
class Ahead {
public:
    static Ahead& get() {
        static Ahead a;
        return a;
    }
    void post(std::weak_ptr<Shared> s, size_t k, How how) {
        {
            std::lock_guard<std::mutex> l(m_);
            if (stop_ || q_.size() >= 8) return;
            if (threads_.empty()) {
                const unsigned n = aheadThreads();
                for (unsigned i = 0; i < n; ++i) threads_.emplace_back([this] { run(); });
            }
            q_.push_back({std::move(s), k, how});
        }
        cv_.notify_one();
    }
    ~Ahead() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
            q_.clear();
        }
        cv_.notify_all();
        for (std::thread& t : threads_) t.join();
    }

private:
    struct Job {
        std::weak_ptr<Shared> s;
        size_t k;
        How how;
    };
    void run() {
        for (;;) {
            Job j;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return stop_ || !q_.empty(); });
                if (stop_) return;
                j = std::move(q_.front());
                q_.pop_front();
            }
            if (auto s = j.s.lock()) {
                try {
                    s->get(j.k, j.how).wait();
                } catch (...) {
                }
            }
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> q_;
    std::vector<std::thread> threads_;
    bool stop_ = false;
};

void Shared::ahead(size_t k, How how) {
    if (k >= frames()) return;
    {
        std::lock_guard<std::mutex> l(lock);
        if (auto it = cache.find(k); it != cache.end() && (how.knownRight || !it->second.unchecked)) return;
    }
    Ahead::get().post(weak_from_this(), k, how);
}

// Every file open, by its name: what the Files on it share (while any is).
std::mutex g_openLock;
std::map<std::string, std::weak_ptr<Shared>> g_open;

std::shared_ptr<Shared> openShared(const std::string& path, std::string& err) {
    Where w;
    if (!whereIs(path, w, err)) return nullptr;
    const uint64_t size = w.size;
    const fs::file_time_type at = w.time;
    std::lock_guard<std::mutex> l(g_openLock);
    for (auto it = g_open.begin(); it != g_open.end();) {  // the ones no longer open go
        if (it->second.expired()) it = g_open.erase(it);
        else ++it;
    }
    if (auto it = g_open.find(path); it != g_open.end())
        if (auto s = it->second.lock(); s && s->fileSize == size && s->mtime == at && s->base == w.base) return s;
    auto s = std::make_shared<Shared>();
    s->path = path;
    s->base = w.base;
    s->fileSize = size;
    s->mtime = at;
    s->file.reset(openFile(w.file, "rb"));
    if (!s->file) {
        err = "cannot open it";
        return nullptr;
    }
    std::string why;  // empty: no seek table there (a plain .zst)
    if (!readSeekTable(s->file.get(), w.base, size, s->table, why) &&
        (!why.empty() || !findFrames(s->file.get(), w.base, size, s->table, why))) {
        err = why;
        return nullptr;
    }
    s->keep = framesKept(s->table.biggest);
    g_open[path] = s;
    return s;
}

}  // namespace

bool isPackedChart(const std::string& name) { return endsWithI(name, ".ghx.zst"); }

std::string unpackedName(const std::string& name) { return endsWithI(name, ".zst") ? name.substr(0, name.size() - 4) : name; }

bool seekableSize(const std::string& path, uint64_t& size, std::string& err) {
    size = 0;
    Where w;
    if (!whereIs(path, w, err)) return false;
    std::unique_ptr<FILE, Closer> f(openFile(w.file, "rb"));
    if (!f) {
        err = "cannot open it";
        return false;
    }
    Table t;
    std::string why;
    if (!readSeekTable(f.get(), w.base, w.size, t, why)) {
        err = why.empty() ? "not in zstd's seekable format (no seek table at its end)" : why;
        return false;
    }
    size = t.rawAt.back();
    return true;
}

bool unpack(const std::string& in, const std::string& out, std::string& err,
            const std::function<bool(uint64_t done, uint64_t total)>& progress) {
    uint64_t total = 0;
    std::string why;
    const bool known = seekableSize(in, total, why);
    if (!known) total = 0;
    // A mod's .ghx.zst read inside its zip: its bytes there (a pipe has no size: read to its end).
    std::string from = in;
    uint64_t base = 0, left = UINT64_MAX;
    if (vfs::inZip(in)) {
        Where w;
        if (!whereIs(in, w, err)) return false;
        from = w.file;
        base = w.base;
        left = w.size;
    }
    std::unique_ptr<FILE, Closer> src(openFile(from, "rb"));
    if (!src || (base && !seekTo(src.get(), int64_t(base), SEEK_SET))) {
        err = "cannot open " + in;
        return false;
    }
    const std::string part = out + ".part";
    std::error_code ec;
    fs::remove(u8path(part), ec);
    std::unique_ptr<FILE, Closer> dst(openFile(part, "wb"));
    if (!dst) {
        err = "cannot write " + part;
        return false;
    }
    std::unique_ptr<ZSTD_DStream, DStreamFree> ds(ZSTD_createDStream());
    if (!ds || ZSTD_isError(ZSTD_initDStream(ds.get()))) {
        err = "out of memory";
        return false;
    }
    std::vector<char> ibuf(1u << 20), obuf(4u << 20);
    uint64_t done = 0, nextReport = kStep;
    size_t last = 0;  // 0 once a frame is whole
    bool any = false, ok = true;
    auto fail = [&](const std::string& e) {
        err = e;
        ok = false;
    };
    while (ok) {
        const size_t got = left ? std::fread(ibuf.data(), 1, size_t(std::min<uint64_t>(ibuf.size(), left)), src.get()) : 0;
        if (left != UINT64_MAX) left -= got;
        if (!got) {
            if (std::ferror(src.get())) fail("cannot read " + in);
            break;
        }
        any = true;
        ZSTD_inBuffer ib{ibuf.data(), got, 0};
        while (ok && ib.pos < ib.size) {
            ZSTD_outBuffer ob{obuf.data(), obuf.size(), 0};
            last = ZSTD_decompressStream(ds.get(), &ob, &ib);
            if (ZSTD_isError(last)) {
                fail(std::string("damaged (") + ZSTD_getErrorName(last) + ")");
                break;
            }
            if (ob.pos && std::fwrite(obuf.data(), 1, ob.pos, dst.get()) != ob.pos) {
                fail("cannot write " + part + " (the disk is full?)");
                break;
            }
            done += ob.pos;
            if (known && done > total) fail("damaged (more than its seek table says)");
            if (progress && done >= nextReport) {
                nextReport = done + kStep;
                if (!progress(done, total)) fail("stopped");
            }
        }
    }
    // What is left in the decoder once the input ends (the last frame's end).
    while (ok && last != 0) {
        ZSTD_inBuffer ib{nullptr, 0, 0};
        ZSTD_outBuffer ob{obuf.data(), obuf.size(), 0};
        last = ZSTD_decompressStream(ds.get(), &ob, &ib);
        if (ZSTD_isError(last)) {
            fail(std::string("damaged (") + ZSTD_getErrorName(last) + ")");
            break;
        }
        if (!ob.pos) {
            fail("it ends before its last frame does");
            break;
        }
        if (std::fwrite(obuf.data(), 1, ob.pos, dst.get()) != ob.pos) fail("cannot write " + part + " (the disk is full?)");
        done += ob.pos;
    }
    if (ok && !any) fail("it is empty");
    if (ok && known && done != total) fail("damaged (" + std::to_string(done) + " bytes of the " + std::to_string(total) + " its seek table says)");
    if (std::fclose(dst.release()) != 0 && ok) fail("cannot write " + part + " (the disk is full?)");
    if (ok) {
        // Whole: in out's place (a rename that does not replace on some systems).
        fs::remove(u8path(out), ec);
        ec.clear();
        fs::rename(u8path(part), u8path(out), ec);
        if (ec) fail("cannot rename " + part + ": " + ec.message());
    }
    if (!ok) {
        fs::remove(u8path(part), ec);
        return false;
    }
    if (progress) progress(done, total ? total : done);
    return true;
}

// ------------------------------------------------------------------- File --

struct File::Impl {
    std::shared_ptr<Shared> s;
    FramePtr cur;  // the frame read last, held while it is
    size_t curK = SIZE_MAX;
    size_t peekedK = SIZE_MAX;  // the frame peekStart unpacked the start of last
    How how;
};

File::File() = default;
File::~File() = default;
File::File(File&&) noexcept = default;
File& File::operator=(File&&) noexcept = default;

bool File::open(const std::string& path, std::string& err) {
    p_.reset();
    auto s = openShared(path, err);
    if (!s) return false;
    p_ = std::make_unique<Impl>();
    p_->s = std::move(s);
    return true;
}

bool File::isOpen() const { return bool(p_); }
uint64_t File::size() const { return p_ ? p_->s->table.rawAt.back() : 0; }
uint64_t File::frames() const { return p_ ? p_->s->frames() : 0; }

bool File::view(uint64_t at, const char*& data, size_t& len, std::string& err) {
    if (!p_) {
        err = "not open";
        return false;
    }
    Shared& s = *p_->s;
    const Table& t = s.table;
    if (at >= t.rawAt.back()) {
        err = "past its end";
        return false;
    }
    size_t k = p_->curK;
    if (!p_->cur || at < t.rawAt[k] || at >= t.rawAt[k + 1]) {
        k = s.frameOf(at);
        const size_t was = p_->curK;
        try {
            p_->cur = s.get(k, p_->how).get();
        } catch (const std::exception& e) {
            err = e.what();
            p_->cur.reset();
            p_->curK = SIZE_MAX;
            return false;
        }
        p_->curK = k;
        // From one frame to the next: the next ones unpacked meanwhile - as
        // many as there are threads for them and frames kept beside this one.
        if (was != SIZE_MAX && k == was + 1)
            for (size_t a = 1, n = std::min<size_t>(aheadThreads(), s.keep - 1); a <= n; ++a) s.ahead(k + a, p_->how);
    }
    const uint64_t off = at - t.rawAt[k];
    data = p_->cur->data.get() + off;
    len = size_t(p_->cur->size - off);
    return true;
}

void File::readAs(bool knownRight, bool findRepeats) {
    if (!p_) return;
    if (p_->how.knownRight != knownRight) {  // the frame at hand unpacked as asked now
        p_->cur.reset();
        p_->curK = SIZE_MAX;
    }
    p_->how = How{knownRight, findRepeats};
}

bool File::repeatEnd(uint64_t at, uint32_t period, uint64_t& end) {
    if (!p_ || !p_->cur || !period) return false;
    const Table& t = p_->s->table;
    const size_t k = p_->curK;
    if (at < t.rawAt[k] || at >= t.rawAt[k + 1]) return false;
    const Frame& fr = *p_->cur;
    const uint64_t off = at - t.rawAt[k];
    if (off < period) return false;  // the bytes a period before are in the frame before
    if (p_->how.repeats) {  // found as it was unpacked
        const std::vector<Repeat>& r = fr.repeats();
        auto it = std::upper_bound(r.begin(), r.end(), off, [](uint64_t v, const Repeat& x) { return v < x.begin; });
        if (it != r.begin() && off < (--it)->end && it->period == period) {
            end = t.rawAt[k] + it->end;
            return true;
        }
    }
    const size_t n = sameFor(fr.data.get() + off, fr.data.get() + (off - period), fr.size - size_t(off));  // compared here
    end = at + n;
    return n >= period;
}

bool File::peekStart(uint64_t at, void* dst, size_t n) {
    constexpr uint64_t kNear = uint64_t(64) << 10;  // bytes this near a frame's start; frames this big at least
    if (!p_ || !n || n > kNear) return false;
    Shared& s = *p_->s;
    const Table& t = s.table;
    if (at >= t.rawAt.back() || n > t.rawAt.back() - at) return false;
    const size_t k = s.frameOf(at);
    const uint64_t off = at - t.rawAt[k], frameBytes = t.rawAt[k + 1] - t.rawAt[k];
    // Not in a small frame (unpacked whole, kept), the one at hand, one
    // unpacked already or the one whose start this File unpacked before: a
    // second look there is a read of it (no start unpacked again and again).
    if (off + n > kNear || frameBytes < 16 * kNear || k == p_->curK || k == p_->peekedK || s.has(k)) return false;
    thread_local std::vector<char> start;
    if (!s.decodeStart(k, size_t(off + n), start)) return false;
    if (start.capacity() > (size_t(1) << 20)) start.shrink_to_fit();
    std::memcpy(dst, start.data() + off, n);
    p_->peekedK = k;
    return true;
}

bool File::read(uint64_t at, void* dst, size_t n, std::string& err) {
    char* out = static_cast<char*>(dst);
    while (n) {
        const char* data;
        size_t len;
        if (!view(at, data, len, err)) return false;
        const size_t k = std::min(n, len);
        std::memcpy(out, data, k);
        out += k;
        at += k;
        n -= k;
    }
    return true;
}

// -------------------------------------------------------------- streambuf --

namespace {

thread_local int g_glances = 0;  // Glance's on this thread

class Buf : public std::streambuf {
public:
    bool open(const std::string& path, std::string& err) {
        if (!f_.open(path, err)) return false;
        size_ = f_.size();
        if (g_glances) f_.readAs(true, false);  // a look at it: what it reads has its own hash (Glance)
        return true;
    }

protected:
    int_type underflow() override {
        if (gptr() && gptr() < egptr()) return traits_type::to_int_type(*gptr());
        const uint64_t at = pos();
        if (at >= size_) return traits_type::eof();
        const char* data;
        size_t len;
        std::string err;
        if (!f_.view(at, data, len, err)) throw std::runtime_error(err);
        char* p = const_cast<char*>(data);  // read only: the get area of an input buffer
        base_ = at;
        setg(p, p, p + len);
        return traits_type::to_int_type(*gptr());
    }
    std::streamsize xsgetn(char* s, std::streamsize n) override {
        // A few bytes just after a seek (a chart's header): where no frame is
        // unpacked yet, only as much of it as they need (File::peekStart).
        if (!gptr() && n > 0) {
            const uint64_t at = base_;
            if (f_.peekStart(at, s, size_t(n))) {
                base_ = at + uint64_t(n);
                return n;
            }
        }
        std::streamsize done = 0;
        while (done < n) {
            if ((!gptr() || gptr() == egptr()) && traits_type::eq_int_type(underflow(), traits_type::eof())) break;
            const std::streamsize k = std::min<std::streamsize>(n - done, egptr() - gptr());
            std::memcpy(s + done, gptr(), size_t(k));
            setg(eback(), gptr() + k, egptr());
            done += k;
        }
        return done;
    }
    std::streamsize showmanyc() override {
        const uint64_t at = pos();
        return at < size_ ? std::streamsize(std::min<uint64_t>(size_ - at, uint64_t(INT64_MAX))) : -1;
    }
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in)) return pos_type(off_type(-1));
        const int64_t from = dir == std::ios_base::beg ? 0 : dir == std::ios_base::cur ? int64_t(pos()) : int64_t(size_);
        const int64_t to = from + int64_t(off);
        if (to < 0 || uint64_t(to) > size_) return pos_type(off_type(-1));
        moveTo(uint64_t(to));
        return pos_type(off_type(to));
    }
    pos_type seekpos(pos_type p, std::ios_base::openmode which) override {
        return seekoff(off_type(p), std::ios_base::beg, which);
    }

private:
    uint64_t pos() const { return gptr() ? base_ + uint64_t(gptr() - eback()) : base_; }
    void moveTo(uint64_t to) {
        if (gptr() && to >= base_ && to - base_ < uint64_t(egptr() - eback())) {
            setg(eback(), eback() + (to - base_), egptr());  // in the frame at hand
            return;
        }
        setg(nullptr, nullptr, nullptr);
        base_ = to;
    }
    File f_;
    uint64_t size_ = 0, base_ = 0;  // base_: where eback() is in what it unpacks to
};

}  // namespace

Glance::Glance() { ++g_glances; }
Glance::~Glance() { --g_glances; }

std::unique_ptr<std::streambuf> openStreambuf(const std::string& path) {
    auto b = std::make_unique<Buf>();
    std::string err;
    if (!b->open(path, err)) throw std::runtime_error(err);
    return b;
}

// ------------------------------------------------------------- ChartBytes --

ChartBytes::~ChartBytes() {
    if (f_) std::fclose(f_);
}

bool ChartBytes::open(const std::string& path, std::string& err) {
    if (f_) {
        std::fclose(f_);
        f_ = nullptr;
    }
    pos_ = 0;
    packed_ = endsWithI(path, ".zst");
    if (packed_) return z_.open(path, err);
    // A plain .ghx of a mod read inside its zip: stored, read there; deflated, unpacked into the cache.
    base_ = 0;
    end_ = UINT64_MAX;
    std::string from = path;
    if (vfs::inZip(path)) {
        Where w;
        if (!whereIs(path, w, err)) return false;
        from = w.file;
        base_ = w.base;
        end_ = w.size;
    }
    f_ = openFile(from, "rb");
    if (!f_ || (base_ && !seekTo(f_, int64_t(base_), SEEK_SET))) {
        if (f_) std::fclose(f_);
        f_ = nullptr;
        err = "cannot open it";
        return false;
    }
    buf_.resize(8u << 20);
    std::setvbuf(f_, buf_.data(), _IOFBF, buf_.size());
    return true;
}

bool ChartBytes::seek(uint64_t at) {
    pos_ = at;
    if (packed_) return true;
    if (!f_ || at > end_ || !seekTo(f_, int64_t(base_ + at), SEEK_SET)) {
        err_ = "cannot read it";
        return false;
    }
    return true;
}

bool ChartBytes::read(void* dst, size_t n) {
    if (packed_) {
        if (!z_.read(pos_, dst, n, err_)) {
            if (err_ == "past its end") err_ = "cut short";
            return false;
        }
        pos_ += n;
        return true;
    }
    if (!f_ || n > end_ - std::min(end_, pos_) || std::fread(dst, 1, n, f_) != n) {
        err_ = "cut short";
        return false;
    }
    pos_ += n;
    return true;
}

bool ChartBytes::peek(size_t n, const char*& data) {
    if (!packed_) return false;
    size_t len = 0;
    std::string why;
    return z_.view(pos_, data, len, why) && len >= n;
}

bool ChartBytes::next(size_t n, const char*& data) {
    if (!peek(n, data)) return false;
    pos_ += n;
    return true;
}

// ---------------------------------------------------------------- packing --

namespace {
constexpr size_t kPackFrame = size_t(64) << 20;  // stream_zip.py's ZST_FRAME
constexpr int kPackLevel = 3, kPackWindow = 23;  // its ZST_LEVEL, ZST_WINDOW
void put32(std::vector<char>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(char((x >> (8 * i)) & 0xFF));
}
}  // namespace

Packer::Packer() = default;
Packer::~Packer() { abort(); }

bool Packer::open(const std::string& out, std::string& err) {
    abort();
#ifndef GH_ENABLE_GHX
    (void)out;
    err = "this build does not pack charts with Zstandard";
    return false;
#else
    path_ = out;
    err_.clear();
    in_ = out_ = 0;
    table_.clear();
    std::error_code ec;
    fs::remove(u8path(out + ".part"), ec);
    f_ = openFile(out + ".part", "wb");
    if (!f_) {
        err = "cannot write " + out;
        return false;
    }
    ZSTD_CCtx* c = ZSTD_createCCtx();
    cctx_ = c;
    if (!c || ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, kPackLevel)) ||
        ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_windowLog, kPackWindow)) ||
        ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1)) ||
        ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_contentSizeFlag, 1))) {
        err = "out of memory";
        abort();
        return false;
    }
    frame_.reserve(kPackFrame);
    return true;
#endif
}

bool Packer::flushFrame() {
#ifdef GH_ENABLE_GHX
    if (frame_.empty()) return true;
    // One frame of what is gathered, its size said (pledged) and its
    // checksum last, written out as it is made (zstd's block at a time:
    // never a second 64 MiB in memory).
    ZSTD_CCtx* c = static_cast<ZSTD_CCtx*>(cctx_);
    if (packed_.size() != ZSTD_CStreamOutSize()) packed_.resize(ZSTD_CStreamOutSize());
    ZSTD_CCtx_reset(c, ZSTD_reset_session_only);
    ZSTD_CCtx_setPledgedSrcSize(c, frame_.size());
    ZSTD_inBuffer ib{frame_.data(), frame_.size(), 0};
    uint64_t wrote = 0;
    for (;;) {
        ZSTD_outBuffer ob{packed_.data(), packed_.size(), 0};
        const size_t left = ZSTD_compressStream2(c, &ob, &ib, ZSTD_e_end);
        if (ZSTD_isError(left)) {
            err_ = std::string("cannot pack it (") + ZSTD_getErrorName(left) + ")";
            return false;
        }
        if (ob.pos && std::fwrite(packed_.data(), 1, ob.pos, f_) != ob.pos) {
            err_ = "cannot write " + path_ + " (the disk is full?)";
            return false;
        }
        wrote += ob.pos;
        if (left == 0) break;
    }
    if (wrote > UINT32_MAX) {
        err_ = "cannot pack it (a frame too big)";
        return false;
    }
    table_.emplace_back(uint32_t(wrote), uint32_t(frame_.size()));
    out_ += wrote;
    frame_.clear();
    return true;
#else
    return false;
#endif
}

bool Packer::write(const void* data, size_t n) {
    if (!f_) {
        if (err_.empty()) err_ = "not open";
        return false;
    }
    const char* p = static_cast<const char*>(data);
    while (n) {
        const size_t k = std::min(n, kPackFrame - frame_.size());
        frame_.insert(frame_.end(), p, p + k);
        p += k;
        n -= k;
        in_ += k;
        if (frame_.size() == kPackFrame && !flushFrame()) return false;
    }
    return true;
}

// Where the manifest of a GHX being packed starts in frame_, when frame_
// ends with the GHX's footer (its tag, and where the manifest starts and its
// length, meeting the end) and the manifest starts in it past its start; 0
// when not so (another file; a manifest begun in a frame written before).
size_t Packer::ghxManifestAt() const {
    if (frame_.size() < 60) return 0;
    const char* foot = frame_.data() + frame_.size() - 52;
    static const char* const kTags[] = {"GHP3", "GHP4", "GHP5", "GHP6", "GHP7", "GHP8", "GHXE", "GHXZ", "GHXD"};
    if (std::none_of(std::begin(kTags), std::end(kTags), [&](const char* t) { return std::memcmp(foot, t, 4) == 0; }))
        return 0;
    uint64_t at = 0, len = 0;
    for (int i = 7; i >= 0; --i) {
        at = at << 8 | uint8_t(foot[4 + i]);
        len = len << 8 | uint8_t(foot[12 + i]);
    }
    const uint64_t start = in_ - frame_.size();  // where frame_ starts in the bytes packed
    if (!len || at <= start || at >= in_ || len != in_ - 52 - at) return 0;
    return size_t(at - start);
}

bool Packer::finish(std::string& err) {
    // A GHX's manifest and footer a frame of their own: a look at the chart
    // (a song list's, ghx::Reader::summary) unpacks them alone, not the tens
    // of MB before them in the same frame.
    if (const size_t cut = f_ ? ghxManifestAt() : 0) {
        std::vector<char> tail(frame_.begin() + std::ptrdiff_t(cut), frame_.end());
        frame_.resize(cut);
        if (!flushFrame()) {
            err = err_;
            abort();
            return false;
        }
        frame_ = std::move(tail);
    }
    if (!f_ || !flushFrame()) {
        err = err_.empty() ? "not open" : err_;
        abort();
        return false;
    }
    // The seek table, last: a skippable frame (each frame packed and unpacked, no checksums), then the seekable magic.
    std::vector<char> t;
    for (const auto& [c, d] : table_) put32(t, c), put32(t, d);
    put32(t, uint32_t(table_.size()));
    t.push_back(0);
    put32(t, 0x8F92EAB1u);
    std::vector<char> head;
    put32(head, 0x184D2A5Eu);
    put32(head, uint32_t(t.size()));
    bool ok = std::fwrite(head.data(), 1, head.size(), f_) == head.size() && std::fwrite(t.data(), 1, t.size(), f_) == t.size();
    ok = std::fflush(f_) == 0 && ok;
    ok = std::fclose(f_) == 0 && ok;
    f_ = nullptr;
    out_ += head.size() + t.size();
    std::error_code ec;
    if (ok) {
        fs::rename(u8path(path_ + ".part"), u8path(path_), ec);
        if (ec) {  // Windows does not rename over a file: the old one goes first
            std::error_code rm;
            fs::remove(u8path(path_), rm);
            ec.clear();
            fs::rename(u8path(path_ + ".part"), u8path(path_), ec);
        }
    }
    if (!ok || ec) {
        err = "cannot write " + path_ + " (the disk is full?)";
        abort();
        return false;
    }
#ifdef GH_ENABLE_GHX
    ZSTD_freeCCtx(static_cast<ZSTD_CCtx*>(cctx_));
#endif
    cctx_ = nullptr;
    frame_.clear();
    frame_.shrink_to_fit();
    packed_.clear();
    packed_.shrink_to_fit();
    return true;
}

void Packer::abort() {
    if (f_) {
        std::fclose(f_);
        f_ = nullptr;
        std::error_code ec;
        fs::remove(u8path(path_ + ".part"), ec);
    }
#ifdef GH_ENABLE_GHX
    if (cctx_) ZSTD_freeCCtx(static_cast<ZSTD_CCtx*>(cctx_));
#endif
    cctx_ = nullptr;
    frame_.clear();
    frame_.shrink_to_fit();
    packed_.clear();
    packed_.shrink_to_fit();
}

struct PackPipe::Impl {
    int readFd = -1;
    std::thread t;
    Packer packer;
    bool ok = false;
    std::string err;
};

PackPipe::PackPipe() = default;
PackPipe::~PackPipe() { abort(); }

FILE* PackPipe::open(const std::string& out, std::string& err) {
    abort();
    auto p = std::make_unique<Impl>();
    if (!p->packer.open(out, err)) return nullptr;
    int fds[2];
#if defined(_WIN32)
    if (_pipe(fds, 1u << 20, _O_BINARY) != 0) {
#else
    std::signal(SIGPIPE, SIG_IGN);  // the packer stopping (no room) fails the writer's write, not the game
    if (::pipe(fds) != 0) {
#endif
        err = "cannot pack " + out + " (no pipe)";
        return nullptr;
    }
#if defined(_WIN32)
    FILE* w = _fdopen(fds[1], "wb");
#else
    FILE* w = ::fdopen(fds[1], "wb");
#endif
    if (!w) {
#if defined(_WIN32)
        _close(fds[0]);
        _close(fds[1]);
#else
        ::close(fds[0]);
        ::close(fds[1]);
#endif
        err = "cannot pack " + out + " (no pipe)";
        return nullptr;
    }
    std::setvbuf(w, nullptr, _IOFBF, 1u << 20);
    p->readFd = fds[0];
    Impl* ip = p.get();
    p->t = std::thread([ip] {
        std::vector<char> buf(4u << 20);
        bool good = true;
        for (;;) {
#if defined(_WIN32)
            const int n = _read(ip->readFd, buf.data(), unsigned(buf.size()));
#else
            const ssize_t n = ::read(ip->readFd, buf.data(), buf.size());
            if (n < 0 && errno == EINTR) continue;
#endif
            if (n <= 0) {
                if (n < 0) good = false, ip->err = "the chart did not come through whole";
                break;
            }
            if (!ip->packer.write(buf.data(), size_t(n))) {
                good = false;
                ip->err = ip->packer.error();
                break;  // closing the pipe below fails the writer's next write: it stops
            }
        }
#if defined(_WIN32)
        _close(ip->readFd);
#else
        ::close(ip->readFd);
#endif
        ip->readFd = -1;
        ip->ok = good;
    });
    p_ = std::move(p);
    return w;
}

bool PackPipe::finish(std::string& err) {
    if (!p_) {
        err = "not open";
        return false;
    }
    if (p_->t.joinable()) p_->t.join();
    bool ok = p_->ok && p_->packer.finish(err);
    if (!p_->ok) {
        err = p_->err;
        p_->packer.abort();
    }
    p_.reset();
    return ok;
}

std::string PackPipe::abort() {
    if (!p_) return {};
    // The writer has closed its end (it fcloses its FILE* first): the thread ends at the pipe's end.
    if (p_->t.joinable()) p_->t.join();
    std::string why = p_->ok ? std::string() : p_->err;
    p_->packer.abort();
    p_.reset();
    return why;
}

bool packFile(const std::string& in, const std::string& out, std::string& err,
              const std::function<bool(uint64_t done, uint64_t total)>& progress) {
    std::unique_ptr<FILE, Closer> src(openFile(in, "rb"));
    if (!src) {
        err = "cannot open " + in;
        return false;
    }
    std::error_code ec;
    const uint64_t total = uint64_t(fs::file_size(u8path(in), ec));
    Packer pk;
    if (!pk.open(out, err)) return false;
    std::vector<char> buf(8u << 20);
    uint64_t next = kPackFrame;
    for (;;) {
        const size_t n = std::fread(buf.data(), 1, buf.size(), src.get());
        if (!n) {
            if (std::ferror(src.get())) {
                err = "cannot read " + in;
                return false;
            }
            break;
        }
        if (!pk.write(buf.data(), n)) {
            err = pk.error();
            return false;
        }
        if (progress && pk.bytesIn() >= next) {
            next = pk.bytesIn() + kPackFrame;
            if (!progress(pk.bytesIn(), total)) {
                err = "stopped";
                return false;
            }
        }
    }
    return pk.finish(err);
}

}  // namespace gh::zst
