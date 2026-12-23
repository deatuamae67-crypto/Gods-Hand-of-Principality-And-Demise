// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "net.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#include "platform.hpp"
#include "process.hpp"

#if defined(_WIN32) && !defined(__ANDROID__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <urlmon.h>
#include <wininet.h>
#endif

namespace gh::net {

namespace fs = std::filesystem;

namespace {
fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

bool finishPart(const std::string& dest, std::string& err) {
    std::error_code ec;
    fs::remove(toPath(dest), ec);
    fs::rename(toPath(dest + ".part"), toPath(dest), ec);
    if (ec) {
        err = "cannot write " + dest;
        fs::remove(toPath(dest + ".part"), ec);
        return false;
    }
    return true;
}

#if defined(_WIN32) && !defined(__ANDROID__)
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

// The download's progress as Windows' downloader tells it, and its stop.
class BindStatus : public IBindStatusCallback {
public:
    explicit BindStatus(Transfer* t) : t_(t) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (riid == IID_IUnknown || riid == IID_IBindStatusCallback) {
            *out = static_cast<IBindStatusCallback*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs_)); }
    ULONG STDMETHODCALLTYPE Release() override { return ULONG(InterlockedDecrement(&refs_)); }  // on the stack: never deleted
    HRESULT STDMETHODCALLTYPE OnStartBinding(DWORD, IBinding*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPriority(LONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OnLowResource(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnProgress(ULONG progress, ULONG progressMax, ULONG, LPCWSTR) override {
        if (!t_) return S_OK;
        t_->done = progress;
        if (progressMax && !t_->total.load()) t_->total = progressMax;
        return t_->stop.load() ? E_ABORT : S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnStopBinding(HRESULT, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBindInfo(DWORD*, BINDINFO*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDataAvailable(DWORD, DWORD, FORMATETC*, STGMEDIUM*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnObjectAvailable(REFIID, IUnknown*) override { return S_OK; }

private:
    Transfer* t_;
    LONG refs_ = 1;
};

// Windows' own downloader (Vista and later): what Internet Explorer uses,
// TLS 1.2 included on an updated Windows 7.
bool windowsGet(const std::string& url, const std::string& part, std::string& err, Transfer* t) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring wu = wide(url);
    DeleteUrlCacheEntryW(wu.c_str());  // the newest copy, not one kept from before
    BindStatus status(t);
    const HRESULT hr = URLDownloadToFileW(nullptr, wu.c_str(), toPath(part).wstring().c_str(), 0, &status);
    if (SUCCEEDED(co)) CoUninitialize();
    if (FAILED(hr)) {
        if (t && t->stop.load()) {
            err = "cancelled";
            return false;
        }
        char buf[64];
        std::snprintf(buf, sizeof buf, "download failed (0x%08lX)", static_cast<unsigned long>(hr));
        err = buf;
        return false;
    }
    return true;
}
#endif
}  // namespace

uint64_t rangeBytes(const std::string& range) {
    if (range.empty()) return 0;
    const size_t dash = range.find('-');
    if (dash == std::string::npos) return 0;
    if (dash == 0) return std::strtoull(range.c_str() + 1, nullptr, 10);
    const uint64_t a = std::strtoull(range.c_str(), nullptr, 10);
    const uint64_t b = std::strtoull(range.c_str() + dash + 1, nullptr, 10);
    return b >= a ? b - a + 1 : 0;
}

Http::Http(const std::string& baseDir) {
    if (!platform::kMobile) curl_ = findProgram(baseDir, "curl", "--version");
}

bool Http::available() const {
#if defined(_WIN32)
    return true;  // curl, or Windows' own downloader
#else
    return platform::kMobile || !curl_.empty();
#endif
}

bool Http::canRange() const { return platform::kMobile || !curl_.empty(); }

namespace {
uint64_t sizeOf(const std::string& path) {
    std::error_code ec;
    const auto n = fs::file_size(toPath(path), ec);
    return ec ? 0 : uint64_t(n);
}

std::string curlError(int code) {
    switch (code) {
        case -2: return "cancelled";
        case -1: return "curl did not start";
        case 6:
        case 7: return "no internet connection";
        case 22: return "the server refused (HTTP error)";
        case 28: return "the connection stalled";
        case 18:
        case 35:
        case 52:
        case 55:
        case 56: return "the connection was cut";
        case 63: return "no ranges";
        default: return "curl failed (" + std::to_string(code) + ")";
    }
}

double clockSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// Waits `sec` seconds, less if `stop` is set meanwhile.
void napFor(double sec, const std::atomic<bool>& stop) {
    for (const double end = clockSec() + sec; !stop.load() && clockSec() < end;)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

// getParallel's record of a download: the file's size, its ranges' size,
// and how much of each range is in dest.part (from the range's start).
struct PartMap {
    uint64_t size = 0, chunk = 0;
    std::vector<uint64_t> have;
    uint64_t start(size_t i) const { return uint64_t(i) * chunk; }
    uint64_t len(size_t i) const { return std::min(chunk, size - start(i)); }
    uint64_t bytes() const {
        uint64_t s = 0;
        for (const uint64_t h : have) s += h;
        return s;
    }
};

// Ranges of 1 to 16 MB, ~64 of them: enough for every connection to stay busy to the end.
uint64_t chunkFor(uint64_t size) { return std::clamp<uint64_t>(size / 64, uint64_t(1) << 20, uint64_t(16) << 20); }

std::string mapOf(const std::string& dest) { return dest + ".part.map"; }
std::string pieceOf(const std::string& dest, size_t i) { return dest + ".part." + std::to_string(i); }

PartMap freshMap(uint64_t size) {
    PartMap m;
    m.size = size;
    m.chunk = chunkFor(size);
    m.have.assign(size_t((size + m.chunk - 1) / m.chunk), 0);
    return m;
}

bool loadMap(const std::string& dest, PartMap& m) {
    std::ifstream in(toPath(mapOf(dest)));
    std::string tag;
    uint64_t s = 0, c = 0;
    if (!(in >> tag >> s >> c) || tag != "GHPART1" || s != m.size || c != m.chunk) return false;
    for (size_t i = 0; i < m.have.size(); ++i) {
        uint64_t h = 0;
        if (!(in >> h)) return false;
        m.have[i] = std::min(h, m.len(i));
    }
    return true;
}

bool saveMap(const std::string& dest, const PartMap& m) {
    const std::string tmp = mapOf(dest) + ".tmp";
    {
        std::ofstream out(toPath(tmp), std::ios::trunc);
        out << "GHPART1 " << m.size << ' ' << m.chunk << '\n';
        for (const uint64_t h : m.have) out << h << ' ';
        out << '\n';
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(toPath(tmp), toPath(mapOf(dest)), ec);
    return !ec;
}

void removePieces(const std::string& dest) {
    const fs::path p = toPath(dest);
    const std::u8string u = p.filename().u8string();
    const std::string stem = std::string(u.begin(), u.end()) + ".part.";
    std::error_code ec;
    std::vector<fs::path> gone;
    for (fs::directory_iterator it(p.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::u8string nu = it->path().filename().u8string();
        const std::string n(nu.begin(), nu.end());
        if (n.size() <= stem.size() || n.compare(0, stem.size(), stem) != 0) continue;
        if (n.find_first_not_of("0123456789", stem.size()) == std::string::npos) gone.push_back(it->path());
    }
    for (const fs::path& g : gone) fs::remove(g, ec);
}

// Bytes [0, n) of the file `from` written into `to` at `at`.
bool copyInto(const std::string& from, std::fstream& to, uint64_t at, uint64_t n) {
    std::ifstream in(toPath(from), std::ios::binary);
    if (!in) return n == 0;
    to.seekp(std::streamoff(at));
    std::vector<char> buf(size_t(1) << 20);
    while (n > 0 && to) {
        in.read(buf.data(), std::streamsize(std::min<uint64_t>(n, buf.size())));
        const std::streamsize got = in.gcount();
        if (got <= 0) return false;
        to.write(buf.data(), got);
        n -= uint64_t(got);
    }
    to.flush();
    return bool(to);
}
}  // namespace

bool lastingError(const std::string& e) {
    return e == "cancelled" || e.rfind("the server refused", 0) == 0 || e.rfind("HTTP 4", 0) == 0 || e.rfind("cannot write", 0) == 0 ||
           e == "disk full?" || e == "curl did not start" || e == "curl was not found" || e == "byte ranges need curl" ||
           e == "no Java environment" || e == "bad URL" || e == "bad address";
}

uint64_t Http::partBytes(const std::string& dest) {
    std::error_code ec;
    if (!fs::exists(toPath(dest + ".part"), ec)) return 0;
    std::ifstream in(toPath(mapOf(dest)));
    std::string tag;
    uint64_t s = 0, c = 0;
    if (!(in >> tag >> s >> c) || tag != "GHPART1") return sizeOf(dest + ".part");
    uint64_t sum = 0, h = 0;
    while (in >> h) sum += h;
    return std::min(sum, s);
}

void Http::removeParts(const std::string& dest) {
    std::error_code ec;
    fs::remove(toPath(dest + ".part"), ec);
    fs::remove(toPath(mapOf(dest)), ec);
    fs::remove(toPath(mapOf(dest) + ".tmp"), ec);
    removePieces(dest);
}

bool Http::get(const std::string& url, const std::string& dest, std::string& err, const std::string& range, Transfer* t,
               bool resume) const {
    std::error_code ec;
    fs::create_directories(toPath(dest).parent_path(), ec);
    const std::string part = dest + ".part";
    resume = resume && range.empty();
    if (!resume) fs::remove(toPath(part), ec);
    auto stopped = [t] { return t && t->stop.load(); };
    bool ok = false;
    if (platform::kMobile) {  // the phone's own downloader (Android's java.net, iOS's NSURLSession)
        for (int attempt = 0; attempt < 3 && !ok && !stopped(); ++attempt)
            ok = platform::download(url, part, err, range, t, resume ? sizeOf(part) : 0);
    } else if (!curl_.empty()) {
        for (int pass = 0; pass < 2 && !ok; ++pass) {
            const bool goOn = resume && pass == 0 && sizeOf(part) > 0;
            // --speed-time: a connection that brings nothing for 30 s (the Wi-Fi gone) ends, to be tried again.
            std::vector<std::string> args = {"-L", "--fail", "--silent", "--show-error", "--retry", "3", "--connect-timeout", "20",
                                             "--speed-limit", "1", "--speed-time", "30", "-A", "GodsHand", "-o", part};
            if (goOn) {  // from where the file left by the last try ends
                args.push_back("-C");
                args.push_back("-");
            }
            if (!range.empty()) {
                args.push_back("-r");
                args.push_back(range);
                // A server that sends the whole file instead stops at the range's size.
                args.push_back("--max-filesize");
                args.push_back(std::to_string(rangeBytes(range) + 65536));
            }
            args.push_back(url);
            const int code = runProcessWatched(curl_, args, [&] {
                if (t) t->done = sizeOf(part);
                return !stopped();
            });
            ok = code == 0;
            if (ok && t) t->done = sizeOf(part);
            if (!ok) err = curlError(code);
            if (ok || !goOn || code != 33) break;
            fs::remove(toPath(part), ec);  // 33: the server cannot send a part - the whole file once more
        }
    } else {
#if defined(_WIN32) && !defined(__ANDROID__)
        if (!range.empty()) {
            err = "byte ranges need curl";
            return false;
        }
        fs::remove(toPath(part), ec);  // no going on with this one: the whole file
        ok = windowsGet(url, part, err, t);
#else
        err = "curl was not found";
#endif
    }
    if (!ok) {
        if (!resume) fs::remove(toPath(part), ec);  // kept to go on from (resume), else gone
        return false;
    }
    return finishPart(dest, err);
}

bool Http::rangeTo(const std::string& url, const std::string& file, uint64_t from, uint64_t to, std::string& err,
                   Transfer* t) const {
    const std::string range = std::to_string(from) + "-" + std::to_string(to);
    const uint64_t want = to - from + 1;
    bool ok = false;
    if (platform::kMobile) {
        ok = platform::download(url, file, err, range, t, 0);
    } else {
        // A server that sends the whole file instead stops at the range's size (63: "no ranges").
        const std::vector<std::string> args = {"-L", "--fail", "--silent", "--show-error", "--connect-timeout", "15",
                                               "--speed-limit", "1", "--speed-time", "30", "-A", "GodsHand", "-r", range,
                                               "--max-filesize", std::to_string(want + 65536), "-o", file, url};
        const int code = runProcessWatched(curl_, args, [&] {
            if (t) t->done = sizeOf(file);
            return !(t && t->stop.load());
        });
        ok = code == 0;
        if (!ok) err = curlError(code);
    }
    const uint64_t got = sizeOf(file);
    if (t) t->done = std::min(got, want);
    if (got > want) {  // the whole file, not the range
        err = "no ranges";
        ok = false;
    } else if (ok && got < want) {
        err = "the connection was cut";
        ok = false;
    }
    return ok;
}

bool Http::getPatient(const std::string& url, const std::string& dest, std::string& err, Transfer* t, double patience) const {
    Transfer own;
    Transfer& tr = t ? *t : own;
    tr.streams = 1;
    uint64_t best = sizeOf(dest + ".part");
    double lastGain = clockSec(), wait = 1;
    for (;;) {
        const bool ok = get(url, dest, err, "", &tr, true);
        if (ok || tr.stop.load() || lastingError(err)) {
            tr.waiting = 0;
            return ok;
        }
        const uint64_t now = sizeOf(dest + ".part");
        if (now > best) {  // bytes came before the cut: tried again at once
            best = now;
            lastGain = clockSec();
            wait = 1;
        }
        const double idle = clockSec() - lastGain;
        if (idle > patience) {
            tr.waiting = 0;
            return false;  // what came stays (dest.part)
        }
        tr.waiting = std::max(1, int(idle));
        napFor(wait, tr.stop);
        wait = std::min(wait * 2, 10.0);
    }
}

bool Http::getParallel(const std::string& url, const std::string& dest, uint64_t size, std::string& err, Transfer* t, int streams,
                       double patience) const {
    Transfer own;
    Transfer& tr = t ? *t : own;
    streams = std::clamp(streams, 1, 16);
    std::error_code ec;
    fs::create_directories(toPath(dest).parent_path(), ec);
    const std::string part = dest + ".part";
    const bool mapped = fs::exists(toPath(mapOf(dest)), ec);
    if (size < (uint64_t(4) << 20) || streams == 1 || !canRange()) {
        if (mapped) removeParts(dest);  // a parallel download's .part has gaps: one connection cannot go on from it
        return getPatient(url, dest, err, &tr, patience);
    }
    PartMap m = freshMap(size);
    const uint64_t partSize = sizeOf(part);
    if (!fs::exists(toPath(part), ec) || partSize > size || !loadMap(dest, m)) {
        // No map of this file: a .part one connection left (an older
        // version's, or the 1-connection setting's) is the file's start.
        const bool fromStart = !mapped && partSize > 0 && partSize <= size;
        m = freshMap(size);
        if (fromStart) {
            for (size_t i = 0; i < m.have.size(); ++i)
                m.have[i] = partSize > m.start(i) ? std::min(m.len(i), partSize - m.start(i)) : 0;
            removePieces(dest);
        } else {
            removeParts(dest);
        }
    }
    for (size_t i = 0; i < m.have.size(); ++i)  // the map never says more than the file holds
        if (m.start(i) + m.have[i] > partSize) m.have[i] = partSize > m.start(i) ? std::min(m.len(i), partSize - m.start(i)) : 0;
    if (!fs::exists(toPath(part), ec)) std::ofstream(toPath(part), std::ios::binary).flush();
    std::fstream file(toPath(part), std::ios::in | std::ios::out | std::ios::binary);
    if (!file) {
        err = "cannot write " + part;
        return false;
    }
    // Pieces a run cut short left: each starts where its range's bytes in the map end.
    for (size_t i = 0; i < m.have.size(); ++i) {
        const std::string piece = pieceOf(dest, i);
        if (!fs::exists(toPath(piece), ec)) continue;
        const uint64_t n = std::min(sizeOf(piece), m.len(i) - m.have[i]);
        if (copyInto(piece, file, m.start(i) + m.have[i], n)) m.have[i] += n;
        fs::remove(toPath(piece), ec);
    }
    saveMap(dest, m);

    struct Work {
        std::mutex mx, fileMx;
        std::vector<char> taken;
        std::vector<Transfer*> live;  // the pieces downloading now
        std::string lastErr;
        bool noRanges = false, lasting = false;
        std::atomic<bool> stopAll{false};
        std::atomic<int> failing{0};  // connections waiting to try again
        std::atomic<int> alive{0};
    } w;
    w.taken.assign(m.have.size(), 0);
    auto stopEverything = [&w] {  // w.mx held
        w.stopAll = true;
        for (Transfer* p : w.live) p->stop = true;
    };
    auto worker = [&] {
        double wait = 1;
        while (!w.stopAll.load()) {
            long i = -1;
            uint64_t from = 0, to = 0;
            Transfer pt;
            pt.keep = true;
            {
                std::lock_guard<std::mutex> lk(w.mx);
                for (size_t k = 0; k < m.have.size(); ++k)
                    if (!w.taken[k] && m.have[k] < m.len(k)) {
                        i = long(k);
                        break;
                    }
                if (i < 0) break;
                w.taken[size_t(i)] = 1;
                from = m.start(size_t(i)) + m.have[size_t(i)];
                to = m.start(size_t(i)) + m.len(size_t(i)) - 1;
                w.live.push_back(&pt);
                if (w.stopAll.load()) pt.stop = true;
            }
            std::string e;
            const std::string piece = pieceOf(dest, size_t(i));
            const bool ok = rangeTo(url, piece, from, to, e, &pt);
            // CANCEL (issue #208): what came goes, without first being put into the .part.
            const bool drop = tr.stop.load() && tr.discard.load();
            const uint64_t got = e == "no ranges" || drop ? 0 : std::min(sizeOf(piece), to - from + 1);
            bool wrote = true;
            if (got) {
                std::lock_guard<std::mutex> lk(w.fileMx);
                wrote = copyInto(piece, file, from, got);
            }
            std::error_code e2;
            fs::remove(toPath(piece), e2);  // before the map says the bytes are in
            {
                std::lock_guard<std::mutex> lk(w.mx);
                if (wrote && got) {
                    m.have[size_t(i)] += got;
                    saveMap(dest, m);
                }
                w.live.erase(std::find(w.live.begin(), w.live.end(), &pt));
                w.taken[size_t(i)] = 0;
                if (!wrote) {
                    w.lastErr = "cannot write " + part + " (is the disk full?)";
                    w.lasting = true;
                } else if (!ok && e != "cancelled") {
                    w.lastErr = e;
                    if (e == "no ranges") w.noRanges = true;
                    else if (lastingError(e)) w.lasting = true;
                }
                if (w.noRanges || w.lasting) stopEverything();
            }
            if (w.stopAll.load() || pt.stop.load()) break;
            if (ok || got > 0) {  // done, or bytes came before the cut: straight on
                wait = 1;
                continue;
            }
            ++w.failing;
            napFor(wait, w.stopAll);
            --w.failing;
            wait = std::min(wait * 2, 10.0);
        }
        --w.alive;
    };
    const int k = int(std::min<size_t>(size_t(streams), m.have.size()));
    tr.streams = k;
    tr.total = size;
    tr.done = m.bytes();
    w.alive = k;
    std::vector<std::thread> threads;
    for (int n = 0; n < k; ++n) threads.emplace_back(worker);
    uint64_t best = m.bytes();
    double lastGain = clockSec();
    bool gaveUp = false;
    while (w.alive.load() > 0) {
        uint64_t done = 0;
        {
            std::lock_guard<std::mutex> lk(w.mx);
            done = m.bytes();
            for (const Transfer* p : w.live) done += p->done.load();
            if ((tr.stop.load() || gaveUp) && !w.stopAll.load()) stopEverything();
        }
        tr.done = std::min(done, size);
        if (done > best) {
            best = done;
            lastGain = clockSec();
        }
        const double idle = clockSec() - lastGain;
        tr.waiting = w.failing.load() > 0 && idle > 2 ? int(idle) : 0;
        if (idle > patience) gaveUp = true;  // what came stays: the next try goes on from it
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    for (std::thread& th : threads) th.join();
    file.close();
    tr.waiting = 0;
    if (tr.stop.load()) {
        err = "cancelled";
        if (tr.discard.load()) removeParts(dest);
        return false;
    }
    if (w.noRanges) {  // a server that takes no ranges: the whole file through one connection
        removeParts(dest);
        return getPatient(url, dest, err, &tr, patience);
    }
    if (m.bytes() < size) {
        err = w.lastErr.empty() ? std::string("no internet connection") : w.lastErr;
        if (gaveUp && !w.lasting) err = "no internet connection for " + std::to_string(int(patience)) + " s (" + err + ")";
        if (m.bytes() == 0) removeParts(dest);  // nothing came: nothing to go on from
        return false;
    }
    tr.done = size;
    if (sizeOf(part) != size) fs::resize_file(toPath(part), size, ec);
    fs::remove(toPath(mapOf(dest)), ec);
    return finishPart(dest, err);
}

bool Http::getText(const std::string& url, const std::string& tmp, std::string& out, std::string& err,
                   const std::string& range) const {
    if (!get(url, tmp, err, range)) return false;
    std::ifstream in(toPath(tmp), std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    const bool ok = !in.bad();
    in.close();
    std::error_code ec;
    fs::remove(toPath(tmp), ec);
    if (!ok) err = "cannot read " + tmp;
    return ok;
}

}  // namespace gh::net
