#include "zst_file.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstring>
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
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <unistd.h>
#endif

#include "common.hpp"
#include "zstd.h"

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

int64_t tellAt(FILE* f) {
#if defined(_WIN32)
    return (int64_t)_ftelli64(f);
#else
    return (int64_t)ftello(f);
#endif
}

uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

struct Closer {
    void operator()(FILE* f) const { std::fclose(f); }
};
struct DStreamFree {
    void operator()(ZSTD_DStream* d) const { ZSTD_freeDStream(d); }
};

constexpr uint32_t kSkippableSeekTable = 0x184D2A5E;  // the seek table's skippable frame
constexpr uint32_t kSeekableMagic = 0x8F92EAB1;       // the file's last four bytes
constexpr uint64_t kStep = 64ull << 20;               // progress, every so many bytes unpacked
constexpr uint64_t kMaxFrame = 1ull << 30;            // the seekable format's own limit (1 GiB unpacked)
constexpr uint64_t kMaxFrames = 1ull << 24;           // 16M frames: an exabyte of 64 MiB ones
constexpr uint64_t kPlainMax = 256ull << 20;          // a .zst without seek table, read whole to find its frames
constexpr size_t kAhead = 2;                          // frames unpacked ahead of one read in order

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
bool readSeekTable(FILE* f, uint64_t fileSize, Table& t, std::string& err) {
    unsigned char foot[9];
    if (fileSize < 17 || !seekTo(f, int64_t(fileSize) - 9, SEEK_SET) || std::fread(foot, 1, 9, f) != 9) return false;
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
    if (!seekTo(f, int64_t(fileSize - tableBytes - 8), SEEK_SET) || std::fread(head, 1, 8, f) != 8 ||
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

// A .zst without a seek table: its frames found one by one (each must say its
// size), skippable ones left out.
bool findFrames(FILE* f, uint64_t fileSize, Table& t, std::string& err) {
    if (fileSize > kPlainMax) {
        err = "not in zstd's seekable format and too big to read in place (unpack it first, or pack it in frames)";
        return false;
    }
    std::vector<char> all(static_cast<size_t>(fileSize));
    if (!seekTo(f, 0, SEEK_SET) || (fileSize && std::fread(all.data(), 1, all.size(), f) != all.size())) {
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
        const unsigned long long raw = ZSTD_getFrameContentSize(all.data() + at, all.size() - at);
        const bool skippable = all.size() - at >= 4 && (le32(reinterpret_cast<const unsigned char*>(all.data() + at)) & 0xFFFFFFF0u) == 0x184D2A50u;
        if (skippable) {  // between frames, nothing it unpacks to: counted in the next frame's start
            t.packedAt.back() += packed;
        } else {
            if (raw == ZSTD_CONTENTSIZE_ERROR || raw == ZSTD_CONTENTSIZE_UNKNOWN) {
                err = "frames that do not say how much they unpack to (unpack it first, or pack it again)";
                return false;
            }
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

struct Frame {
    std::unique_ptr<char[]> data;
    size_t size = 0;
};
using FramePtr = std::shared_ptr<const Frame>;

// One file, open once for every File on it: its table and the frames
// unpacked lately.
struct Shared : std::enable_shared_from_this<Shared> {
    std::string path;
    uint64_t fileSize = 0;
    fs::file_time_type mtime{};
    Table table;
    size_t keep = 3;
    std::mutex fileLock;
    std::unique_ptr<FILE, Closer> file;  // under fileLock
    std::mutex lock;
    std::unordered_map<size_t, std::shared_future<FramePtr>> cache;  // under lock
    std::list<size_t> recent;                                        // most recent first
    std::unordered_map<size_t, std::list<size_t>::iterator> where;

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

    FramePtr decode(size_t k) {
        const uint64_t packedBytes = table.packedAt[k + 1] - table.packedAt[k];
        const uint64_t rawBytes = table.rawAt[k + 1] - table.rawAt[k];
        std::unique_ptr<char[]> packed(new char[size_t(packedBytes) + 1]);
        {
            std::lock_guard<std::mutex> l(fileLock);
            if (!seekTo(file.get(), int64_t(table.packedAt[k]), SEEK_SET) ||
                std::fread(packed.get(), 1, size_t(packedBytes), file.get()) != packedBytes)
                throw std::runtime_error("cannot read frame " + std::to_string(k + 1) + " of it");
        }
        auto fr = std::make_shared<Frame>();
        fr->data.reset(new char[size_t(rawBytes) + 1]);
        fr->size = size_t(rawBytes);
        ZSTD_DCtx* d = threadDecoder();
        if (!d) throw std::runtime_error("out of memory");
        const size_t got = ZSTD_decompressDCtx(d, fr->data.get(), fr->size, packed.get(), size_t(packedBytes));
        if (ZSTD_isError(got))
            throw std::runtime_error("frame " + std::to_string(k + 1) + " of it is damaged (" + ZSTD_getErrorName(got) + ")");
        if (got != rawBytes)
            throw std::runtime_error("frame " + std::to_string(k + 1) + " of it unpacks to " + std::to_string(got) +
                                     " bytes, its seek table says " + std::to_string(rawBytes));
        return fr;
    }

    // Frame k, unpacked here or by whoever asked for it first.
    std::shared_future<FramePtr> get(size_t k) {
        std::promise<FramePtr> mine;
        std::shared_future<FramePtr> fut;
        {
            std::lock_guard<std::mutex> l(lock);
            auto it = cache.find(k);
            if (it != cache.end()) {
                touch(k);
                return it->second;
            }
            fut = mine.get_future().share();
            cache.emplace(k, fut);
            touch(k);
            trim();
        }
        try {
            mine.set_value(decode(k));
        } catch (...) {
            {
                std::lock_guard<std::mutex> l(lock);
                forget(k);
            }
            mine.set_exception(std::current_exception());
        }
        return fut;
    }

    void ahead(size_t k);
};

// The threads that unpack frames ahead of a reader (two at most), for the
// life of the game.
class Ahead {
public:
    static Ahead& get() {
        static Ahead a;
        return a;
    }
    void post(std::weak_ptr<Shared> s, size_t k) {
        {
            std::lock_guard<std::mutex> l(m_);
            if (stop_ || q_.size() >= 8) return;
            if (threads_.empty()) {
                const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
                const unsigned n = std::clamp(hw > 1 ? hw - 1 : 1u, 1u, 2u);
                for (unsigned i = 0; i < n; ++i) threads_.emplace_back([this] { run(); });
            }
            q_.push_back({std::move(s), k});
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
                    s->get(j.k).wait();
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

void Shared::ahead(size_t k) {
    if (k >= frames()) return;
    {
        std::lock_guard<std::mutex> l(lock);
        if (cache.count(k)) return;
    }
    Ahead::get().post(weak_from_this(), k);
}

// Every file open, by its name: what the Files on it share (while any is).
std::mutex g_openLock;
std::map<std::string, std::weak_ptr<Shared>> g_open;

std::shared_ptr<Shared> openShared(const std::string& path, std::string& err) {
    std::error_code ec;
    const fs::path p = u8path(path);
    const uint64_t size = fs::file_size(p, ec);
    if (ec) {
        err = "cannot open it";
        return nullptr;
    }
    const fs::file_time_type at = fs::last_write_time(p, ec);
    std::lock_guard<std::mutex> l(g_openLock);
    for (auto it = g_open.begin(); it != g_open.end();) {  // the ones no longer open go
        if (it->second.expired()) it = g_open.erase(it);
        else ++it;
    }
    if (auto it = g_open.find(path); it != g_open.end())
        if (auto s = it->second.lock(); s && s->fileSize == size && s->mtime == at) return s;
    auto s = std::make_shared<Shared>();
    s->path = path;
    s->fileSize = size;
    s->mtime = at;
    s->file.reset(openFile(path, "rb"));
    if (!s->file) {
        err = "cannot open it";
        return nullptr;
    }
    std::string why;  // empty: no seek table there (a plain .zst)
    if (!readSeekTable(s->file.get(), size, s->table, why) && (!why.empty() || !findFrames(s->file.get(), size, s->table, why))) {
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
    std::unique_ptr<FILE, Closer> f(openFile(path, "rb"));
    if (!f) {
        err = "cannot open it";
        return false;
    }
    if (!seekTo(f.get(), 0, SEEK_END)) {
        err = "cannot read it";
        return false;
    }
    const int64_t fileSize = tellAt(f.get());
    Table t;
    std::string why;
    if (fileSize < 0 || !readSeekTable(f.get(), uint64_t(fileSize), t, why)) {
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
    std::unique_ptr<FILE, Closer> src(openFile(in, "rb"));
    if (!src) {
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
        const size_t got = std::fread(ibuf.data(), 1, ibuf.size(), src.get());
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
            p_->cur = s.get(k).get();
        } catch (const std::exception& e) {
            err = e.what();
            p_->cur.reset();
            p_->curK = SIZE_MAX;
            return false;
        }
        p_->curK = k;
        // From one frame to the next: the next ones unpacked meanwhile.
        if (was != SIZE_MAX && k == was + 1)
            for (size_t a = 1; a <= kAhead; ++a) s.ahead(k + a);
    }
    const uint64_t off = at - t.rawAt[k];
    data = p_->cur->data.get() + off;
    len = size_t(p_->cur->size - off);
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

class Buf : public std::streambuf {
public:
    bool open(const std::string& path, std::string& err) {
        if (!f_.open(path, err)) return false;
        size_ = f_.size();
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
    f_ = openFile(path, "rb");
    if (!f_) {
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
    if (!f_ || !seekTo(f_, int64_t(at), SEEK_SET)) {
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
    if (!f_ || std::fread(dst, 1, n, f_) != n) {
        err_ = "cut short";
        return false;
    }
    pos_ += n;
    return true;
}

}  // namespace gh::zst
