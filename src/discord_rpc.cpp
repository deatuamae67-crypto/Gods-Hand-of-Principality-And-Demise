// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "discord_rpc.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__ANDROID__) && !defined(GH_IOS)
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#define GH_DISCORD_UNIX 1
#endif

namespace gh::discord {

// The owner's application (issue #81). An application id is public: it only
// names the application whose name and pictures Discord shows.
const char* const kAppId = "1579560991270903880";
// Pulseforge Rewrite's icon. Discord keeps the pictures it fetched by their
// address, so a new address ("?pfr") makes it fetch the new icon (#132).
const char* const kIconUrl =
    "https://raw.githubusercontent.com/deatuamae67-crypto/Gods-Hand-of-Principality-And-Demise/main/ios/icons/AppIcon1024.png?pfr";
// The name Discord shows for the game (the member list, the profile) in
// place of the application's registered one (#132).
const char* const kGameName = "Pulseforge Rewrite";

std::string jsonString(const std::string& s, size_t maxBytes) {
    // Discord takes 128 bytes a field: cut before that, on a whole UTF-8 character.
    size_t n = s.size();
    if (n > maxBytes) {
        n = maxBytes;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    }
    std::string o = "\"";
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') o += '\\', o += char(c);
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        } else o += char(c);
    }
    return o + "\"";
}

std::string frame(uint32_t opcode, const std::string& json) {
    std::string f(8, '\0');
    const uint32_t len = uint32_t(json.size());
    for (int i = 0; i < 4; ++i) {
        f[size_t(i)] = char((opcode >> (8 * i)) & 0xFF);
        f[size_t(4 + i)] = char((len >> (8 * i)) & 0xFF);
    }
    return f + json;
}

std::string activityCommand(const Activity& a, long pid, const std::string& nonce) {
    std::string act = "{";
    bool first = true;
    auto field = [&](const std::string& k, const std::string& v) {
        act += (first ? "" : ",") + jsonString(k) + ":" + v;
        first = false;
    };
    if (!a.name.empty()) field("name", jsonString(a.name));
    if (!a.details.empty()) field("details", jsonString(a.details));
    if (!a.state.empty()) field("state", jsonString(a.state));
    if (a.startEpoch > 0 || a.endEpoch > 0) {
        std::string t = "{";
        if (a.startEpoch > 0) t += "\"start\":" + std::to_string(a.startEpoch);
        if (a.endEpoch > 0) t += std::string(a.startEpoch > 0 ? "," : "") + "\"end\":" + std::to_string(a.endEpoch);
        field("timestamps", t + "}");
    }
    if (!a.largeImage.empty()) {
        std::string as = "{\"large_image\":" + jsonString(a.largeImage);
        if (!a.largeText.empty()) as += ",\"large_text\":" + jsonString(a.largeText);
        field("assets", as + "}");
    }
    field("instance", "false");
    act += "}";
    return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) + ",\"activity\":" + act + "},\"nonce\":" +
           jsonString(nonce) + "}";
}

namespace {

#if defined(_WIN32) || defined(GH_DISCORD_UNIX)
// One connection to Discord's IPC.
class Pipe {
public:
    ~Pipe() { close(); }
    bool open() const {
#if defined(_WIN32)
        return h_ != INVALID_HANDLE_VALUE;
#else
        return fd_ >= 0;
#endif
    }
    bool connect() {
        close();
#if defined(_WIN32)
        for (int i = 0; i < 10; ++i) {
            const std::wstring name = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
            h_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h_ != INVALID_HANDLE_VALUE) return true;
        }
        return false;
#else
        std::vector<std::string> dirs;
        for (const char* env : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"})
            if (const char* v = std::getenv(env); v && *v) dirs.push_back(v);
        dirs.push_back("/tmp");
        for (const std::string& d : dirs)
            for (const char* sub : {"", "app/com.discordapp.Discord/", "snap.discord/", ".flatpak/dev.vencord.Vesktop/xdg-run/"})
                for (int i = 0; i < 10; ++i) {
                    const std::string path = d + "/" + sub + "discord-ipc-" + std::to_string(i);
                    sockaddr_un addr{};
                    if (path.size() >= sizeof addr.sun_path) continue;
                    addr.sun_family = AF_UNIX;
                    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
                    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
                    if (fd < 0) return false;
#ifdef SO_NOSIGPIPE
                    const int one = 1;
                    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
                    timeval tv{2, 0};
                    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
                    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
                    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0) {
                        fd_ = fd;
                        return true;
                    }
                    ::close(fd);
                }
        return false;
#endif
    }
    void close() {
#if defined(_WIN32)
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
#else
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
    }
    bool write(const std::string& data) {
        size_t done = 0;
        while (done < data.size()) {
#if defined(_WIN32)
            DWORD w = 0;
            if (!WriteFile(h_, data.data() + done, DWORD(data.size() - done), &w, nullptr) || w == 0) return false;
#else
#ifdef MSG_NOSIGNAL
            const ssize_t w = send(fd_, data.data() + done, data.size() - done, MSG_NOSIGNAL);
#else
            const ssize_t w = send(fd_, data.data() + done, data.size() - done, 0);
#endif
            if (w <= 0) return false;
#endif
            done += size_t(w);
        }
        return true;
    }
    // One frame back (its opcode), waiting up to about two seconds.
    bool read(uint32_t& opcode, std::string& json) {
        unsigned char head[8];
        if (!readAll(head, 8)) return false;
        opcode = uint32_t(head[0]) | uint32_t(head[1]) << 8 | uint32_t(head[2]) << 16 | uint32_t(head[3]) << 24;
        const uint32_t len = uint32_t(head[4]) | uint32_t(head[5]) << 8 | uint32_t(head[6]) << 16 | uint32_t(head[7]) << 24;
        if (len > (1u << 20)) return false;
        json.assign(len, '\0');
        return len == 0 || readAll(reinterpret_cast<unsigned char*>(json.data()), len);
    }

private:
    bool readAll(unsigned char* p, size_t n) {
        size_t got = 0;
#if defined(_WIN32)
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (got < n) {
            DWORD avail = 0;
            if (!PeekNamedPipe(h_, nullptr, 0, nullptr, &avail, nullptr)) return false;
            if (avail == 0) {
                if (std::chrono::steady_clock::now() > until) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            DWORD r = 0;
            if (!ReadFile(h_, p + got, DWORD(std::min<size_t>(n - got, avail)), &r, nullptr) || r == 0) return false;
            got += r;
        }
#else
        while (got < n) {
            const ssize_t r = recv(fd_, p + got, n - got, 0);
            if (r <= 0) return false;
            got += size_t(r);
        }
#endif
        return true;
    }
#if defined(_WIN32)
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

long processId() {
#if defined(_WIN32)
    return long(GetCurrentProcessId());
#else
    return long(getpid());
#endif
}
#endif

std::mutex g_m;
std::condition_variable g_cv;
std::thread g_worker;
bool g_running = false, g_dirty = false;
bool g_haveLatest = false;  // the game has said what it is doing (nothing is sent before)
Activity g_latest;
std::string g_appId;
std::atomic<bool> g_connected{false};

void run() {
#if defined(_WIN32) || defined(GH_DISCORD_UNIX)
    using clock = std::chrono::steady_clock;
    Pipe pipe;
    std::string helloId;
    Activity sent;
    bool haveSent = false;
    clock::time_point lastTry{}, lastSend{};
    unsigned nonce = 0;
    bool held = false;  // a change waits for the four seconds between sends
    for (;;) {
        std::unique_lock<std::mutex> lk(g_m);
        // A held change sleeps until it may be sent (a newer one only takes
        // its place); otherwise the next change, or a second for a retry.
        if (held) g_cv.wait_until(lk, lastSend + std::chrono::seconds(4), [] { return !g_running; });
        else g_cv.wait_for(lk, std::chrono::seconds(1), [] { return !g_running || g_dirty; });
        held = false;
        if (!g_running) break;
        const Activity a = g_latest;
        const bool have = g_haveLatest;
        const std::string id = g_appId;
        g_dirty = false;
        lk.unlock();
        if (id.empty()) {
            pipe.close();
            g_connected = false;
            continue;
        }
        const auto now = clock::now();
        if (!pipe.open() || helloId != id) {
            if (now - lastTry < std::chrono::seconds(15)) continue;  // Discord closed: look again later
            lastTry = now;
            g_connected = false;
            haveSent = false;
            if (!pipe.connect()) continue;
            uint32_t op = 0;
            std::string reply;
            if (!pipe.write(frame(0, "{\"v\":1,\"client_id\":" + jsonString(id, 64) + "}")) || !pipe.read(op, reply) || op != 1) {
                pipe.close();
                continue;
            }
            helloId = id;
            g_connected = true;
        }
        // The hello goes at once (the Options say Discord answered), the status
        // once there is one: an empty one would stay on Discord four seconds.
        if (!have || (haveSent && sent == a)) continue;
        if (haveSent && now - lastSend < std::chrono::seconds(4)) {
            held = true;  // Discord takes a change every four seconds
            continue;
        }
        uint32_t op = 0;
        std::string reply;
        if (!pipe.write(frame(1, activityCommand(a, processId(), std::to_string(++nonce)))) || !pipe.read(op, reply)) {
            pipe.close();
            g_connected = false;
            continue;
        }
        sent = a;
        haveSent = true;
        lastSend = now;
    }
    if (pipe.open())  // closing: no activity left behind
        pipe.write(frame(1, "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(processId()) +
                                "},\"nonce\":\"bye\"}"));
#endif
}

}  // namespace

void start(const std::string& appId) {
    std::lock_guard<std::mutex> lk(g_m);
    g_appId = appId;
    g_dirty = true;
    if (!g_running && !appId.empty()) {
        g_running = true;
        g_worker = std::thread(run);
    }
    g_cv.notify_all();
}

void set(const Activity& a) {
    std::lock_guard<std::mutex> lk(g_m);
    if (g_haveLatest && g_latest == a) return;
    g_latest = a;
    g_haveLatest = true;
    g_dirty = true;
    g_cv.notify_all();
}

void stop() {
    {
        std::lock_guard<std::mutex> lk(g_m);
        g_running = false;
        g_cv.notify_all();
    }
    if (g_worker.joinable()) g_worker.join();
    std::lock_guard<std::mutex> lk(g_m);  // a later start() waits for its own status
    g_latest = Activity();
    g_haveLatest = g_dirty = false;
    g_connected = false;
}

bool connected() { return g_connected; }

}  // namespace gh::discord
