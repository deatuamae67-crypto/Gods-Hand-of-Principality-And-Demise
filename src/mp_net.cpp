// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "mp_net.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace gh::mp {

namespace {

#if defined(_WIN32)
using Sock = SOCKET;
constexpr intptr_t kBad = -1;
Sock sockOf(intptr_t s) { return Sock(s); }
void closeSock(intptr_t s) { closesocket(sockOf(s)); }
bool wouldBlock() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEINTR;
}
intptr_t fromSock(Sock s) { return s == INVALID_SOCKET ? kBad : intptr_t(s); }
#else
using Sock = int;
constexpr intptr_t kBad = -1;
Sock sockOf(intptr_t s) { return Sock(s); }
void closeSock(intptr_t s) { ::close(sockOf(s)); }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR; }
intptr_t fromSock(Sock s) { return s < 0 ? kBad : intptr_t(s); }
#endif

#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

bool setNonBlocking(intptr_t s) {
#if defined(_WIN32)
    u_long on = 1;
    return ioctlsocket(sockOf(s), FIONBIO, &on) == 0;
#else
    const int fl = fcntl(sockOf(s), F_GETFL, 0);
    return fl >= 0 && fcntl(sockOf(s), F_SETFL, fl | O_NONBLOCK) == 0;
#endif
}

void tuneTcp(intptr_t s) {
    int on = 1;
    setsockopt(sockOf(s), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);  // voice and scores at once
#if defined(SO_NOSIGPIPE)
    setsockopt(sockOf(s), SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&on), sizeof on);
#endif
}

std::string addrText(const sockaddr* a) {
    char buf[INET6_ADDRSTRLEN] = {};
    if (a->sa_family == AF_INET) inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(a)->sin_addr, buf, sizeof buf);
    else if (a->sa_family == AF_INET6) inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(a)->sin6_addr, buf, sizeof buf);
    return buf;
}

// Crockford's base 32: no I, L, O or U (read as 1, 1, 0 and V when typed).
constexpr char kCode[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
int codeValue(char c) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (c == 'O') c = '0';
    if (c == 'I' || c == 'L') c = '1';
    if (c == 'U') c = 'V';
    for (int i = 0; i < 32; ++i)
        if (kCode[i] == c) return i;
    return -1;
}
// The code's 2 spare bits: a hash of the 48 (a changed letter changes them 3 times in 4).
uint64_t checkOf(uint64_t v48) { return ((v48 * 0x9E3779B97F4A7C15ull) >> 62) & 3; }
}  // namespace

double steadyNow() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------------ bytes --

Writer& Writer::u8(uint8_t v) {
    b.push_back(char(v));
    return *this;
}
Writer& Writer::u16(uint16_t v) {
    for (int i = 0; i < 2; ++i) b.push_back(char((v >> (8 * i)) & 0xFF));
    return *this;
}
Writer& Writer::u32(uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(char((v >> (8 * i)) & 0xFF));
    return *this;
}
Writer& Writer::u64(uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(char((v >> (8 * i)) & 0xFF));
    return *this;
}
Writer& Writer::f32(float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, 4);
    return u32(u);
}
Writer& Writer::str(std::string_view s, size_t max) {
    if (s.size() > max) s = s.substr(0, max);
    if (s.size() > 0xFFFF) s = s.substr(0, 0xFFFF);
    u16(uint16_t(s.size()));
    b.append(s.data(), s.size());
    return *this;
}
Writer& Writer::raw(std::string_view s) {
    b.append(s.data(), s.size());
    return *this;
}

uint8_t Reader::u8() {
    if (at + 1 > s.size()) {
        ok = false;
        return 0;
    }
    return uint8_t(s[at++]);
}
uint16_t Reader::u16() {
    uint16_t v = 0;
    for (int i = 0; i < 2; ++i) v = uint16_t(v | (uint16_t(u8()) << (8 * i)));
    return v;
}
uint32_t Reader::u32() {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= uint32_t(u8()) << (8 * i);
    return v;
}
uint64_t Reader::u64() {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= uint64_t(u8()) << (8 * i);
    return v;
}
float Reader::f32() {
    const uint32_t u = u32();
    float v = 0;
    std::memcpy(&v, &u, 4);
    return v;
}
std::string Reader::str(size_t max) {
    const size_t n = u16();
    if (!ok || at + n > s.size()) {
        ok = false;
        return {};
    }
    std::string r(s.substr(at, std::min(n, max)));
    at += n;
    return r;
}
std::string Reader::rest() {
    std::string r(s.substr(std::min(at, s.size())));
    at = s.size();
    return r;
}

// ---------------------------------------------------------------- sockets --

void netInit() {
#if defined(_WIN32)
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
    });
#endif
}

Conn::Conn(intptr_t socket) : s_(socket) {
    if (s_ < 0) return;
    setNonBlocking(s_);
    tuneTcp(s_);
    sockaddr_storage a{};
    socklen_t n = sizeof a;
    if (getpeername(sockOf(s_), reinterpret_cast<sockaddr*>(&a), &n) == 0) peer_ = addrText(reinterpret_cast<sockaddr*>(&a));
}

Conn::~Conn() { close(); }

void Conn::close() {
    if (s_ >= 0) closeSock(s_);
    s_ = -1;
}

void Conn::send(uint8_t type, std::string_view payload) {
    if (s_ < 0) return;
    if (outAt_ > 0 && outAt_ == out_.size()) {
        out_.clear();
        outAt_ = 0;
    }
    Writer w;
    w.u32(uint32_t(payload.size() + 1)).u8(type).raw(payload);
    out_ += w.b;
}

bool Conn::flush() {
    if (s_ < 0) return false;
    while (outAt_ < out_.size()) {
        const size_t want = std::min<size_t>(out_.size() - outAt_, 1 << 20);
        const auto n = ::send(sockOf(s_), out_.data() + outAt_, int(want), kSendFlags);
        if (n > 0) {
            outAt_ += size_t(n);
            continue;
        }
        if (n < 0 && wouldBlock()) break;
        close();
        return false;
    }
    if (outAt_ == out_.size()) {
        out_.clear();
        outAt_ = 0;
    } else if (out_.size() - outAt_ > (size_t(8) << 20)) {  // 8 MB it cannot take: a connection gone quiet
        close();
        return false;
    }
    return true;
}

bool Conn::pump(std::vector<std::pair<uint8_t, std::string>>& out) {
    if (s_ < 0) return false;
    char buf[16384];
    for (;;) {
        const auto n = ::recv(sockOf(s_), buf, int(sizeof buf), 0);
        if (n > 0) {
            in_.append(buf, size_t(n));
            if (in_.size() > 4 * kMaxFrame) break;  // read the messages first
            continue;
        }
        if (n < 0 && wouldBlock()) break;
        // 0: closed by the other side; < 0: broken. What came is still read.
        size_t at = 0;
        while (in_.size() - at >= 4) {
            Reader r(std::string_view(in_).substr(at, 4));
            const uint32_t len = r.u32();
            if (len == 0 || len > kMaxFrame || in_.size() - at - 4 < len) break;
            out.emplace_back(uint8_t(in_[at + 4]), in_.substr(at + 5, len - 1));
            at += 4 + len;
        }
        in_.clear();
        close();
        return false;
    }
    size_t at = 0;
    while (in_.size() - at >= 4) {
        Reader r(std::string_view(in_).substr(at, 4));
        const uint32_t len = r.u32();
        if (len == 0 || len > kMaxFrame) {  // not this game's messages
            close();
            return false;
        }
        if (in_.size() - at - 4 < len) break;
        out.emplace_back(uint8_t(in_[at + 4]), in_.substr(at + 5, len - 1));
        at += 4 + len;
    }
    in_.erase(0, at);
    return true;
}

Listener::~Listener() { close(); }

bool Listener::listen(uint16_t port, std::string& err) {
    netInit();
    close();
    const intptr_t s = fromSock(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (s < 0) {
        err = "cannot open a socket";
        return false;
    }
#if !defined(_WIN32)
    int on = 1;  // a room closed a moment ago leaves its port taken a while (TIME_WAIT) without this
    setsockopt(sockOf(s), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(port);
    if (::bind(sockOf(s), reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(sockOf(s), 16) != 0) {
        closeSock(s);
        err = "port " + std::to_string(port) + " is taken";
        return false;
    }
    setNonBlocking(s);
    s_ = s;
    port_ = port;
    return true;
}

std::unique_ptr<Conn> Listener::accept() {
    if (s_ < 0) return nullptr;
    const intptr_t c = fromSock(::accept(sockOf(s_), nullptr, nullptr));
    if (c < 0) return nullptr;
    return std::make_unique<Conn>(c);
}

void Listener::close() {
    if (s_ >= 0) closeSock(s_);
    s_ = -1;
}

std::unique_ptr<Conn> connectTo(const std::string& host, uint16_t port, int timeoutMs, std::string& err) {
    netInit();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list) != 0 || !list) {
        err = "no such address: " + host;
        return nullptr;
    }
    err = "nobody answered at " + host + ":" + std::to_string(port);
    std::unique_ptr<Conn> got;
    for (addrinfo* ai = list; ai && !got; ai = ai->ai_next) {
        const intptr_t s = fromSock(::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
        if (s < 0) continue;
        setNonBlocking(s);
        const int r = ::connect(sockOf(s), ai->ai_addr, int(ai->ai_addrlen));
        bool ok = r == 0;
        if (!ok && wouldBlock()) {
#if defined(_WIN32)
            fd_set wr, ex;
            FD_ZERO(&wr);
            FD_ZERO(&ex);
            FD_SET(sockOf(s), &wr);
            FD_SET(sockOf(s), &ex);
            timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
            const int sel = select(0, nullptr, &wr, &ex, &tv);
            ok = sel > 0 && FD_ISSET(sockOf(s), &wr);
#else
            pollfd p{sockOf(s), POLLOUT, 0};
            ok = poll(&p, 1, timeoutMs) > 0 && (p.revents & POLLOUT);
#endif
            if (ok) {
                int e = 0;
                socklen_t n = sizeof e;
                getsockopt(sockOf(s), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&e), &n);
                ok = e == 0;
                if (!ok) err = "the room at " + host + ":" + std::to_string(port) + " refused the connection";
            }
        }
        if (ok) got = std::make_unique<Conn>(s);
        else closeSock(s);
    }
    freeaddrinfo(list);
    if (got) err.clear();
    return got;
}

void waitReadable(const std::vector<intptr_t>& sockets, int ms) {
    std::vector<intptr_t> open;
    for (const intptr_t s : sockets)
        if (s >= 0) open.push_back(s);
    if (open.empty()) {  // no sockets: a plain wait
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return;
    }
#if defined(_WIN32)
    fd_set rd;
    FD_ZERO(&rd);
    for (const intptr_t s : open) FD_SET(sockOf(s), &rd);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    select(0, &rd, nullptr, nullptr, &tv);
#else
    std::vector<pollfd> p;
    for (const intptr_t s : open) p.push_back({sockOf(s), POLLIN, 0});
    poll(p.data(), nfds_t(p.size()), ms);
#endif
}

// -------------------------------------------------------------------- LAN --

LanBeacon::~LanBeacon() { close(); }

bool LanBeacon::open() {
    netInit();
    if (s_ >= 0) return true;
    const intptr_t s = fromSock(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (s < 0) return false;
    int on = 1;
    setsockopt(sockOf(s), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
    setNonBlocking(s);
    s_ = s;
    return true;
}

void LanBeacon::say(uint16_t port, const std::string& name, int players, const char* to) {
    if (s_ < 0 && !open()) return;
    Writer w;
    w.raw("PFRW").u16(kProtocol).u16(port).u16(uint16_t(std::clamp(players, 0, 0xFFFF))).str(name, 64);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kLanPort);
    a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    if (to) inet_pton(AF_INET, to, &a.sin_addr);
    ::sendto(sockOf(s_), w.b.data(), int(w.b.size()), 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
}

void LanBeacon::close() {
    if (s_ >= 0) closeSock(s_);
    s_ = -1;
}

LanBrowser::~LanBrowser() { close(); }

bool LanBrowser::open() {
    netInit();
    if (s_ >= 0) return true;
    const intptr_t s = fromSock(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (s < 0) return false;
    int on = 1;  // more than one game on a computer hears the rooms
    setsockopt(sockOf(s), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
#if defined(SO_REUSEPORT) && !defined(_WIN32)
    setsockopt(sockOf(s), SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&on), sizeof on);
#endif
    setsockopt(sockOf(s), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kLanPort);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(sockOf(s), reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        closeSock(s);
        return false;
    }
    setNonBlocking(s);
    s_ = s;
    return true;
}

const std::vector<LanRoom>& LanBrowser::poll() {
    const double now = steadyNow();
    if (s_ >= 0) {
        char buf[512];
        for (int i = 0; i < 64; ++i) {
            sockaddr_in from{};
            socklen_t n = sizeof from;
            const auto got = ::recvfrom(sockOf(s_), buf, int(sizeof buf), 0, reinterpret_cast<sockaddr*>(&from), &n);
            if (got <= 0) break;
            Reader r(std::string_view(buf, size_t(got)));
            if (got < 4 || std::memcmp(buf, "PFRW", 4) != 0) continue;
            r.at = 4;
            const uint16_t proto = r.u16(), port = r.u16(), players = r.u16();
            std::string name = r.str(64);
            if (!r.ok || proto != kProtocol || port == 0) continue;
            for (char& c : name)
                if (static_cast<unsigned char>(c) < 0x20) c = ' ';
            const std::string addr = addrText(reinterpret_cast<sockaddr*>(&from));
            auto it = std::find_if(rooms_.begin(), rooms_.end(), [&](const LanRoom& x) { return x.address == addr && x.port == port; });
            if (it == rooms_.end()) {
                rooms_.push_back({addr, port, name, int(players), now});
            } else {
                it->name = name;
                it->players = int(players);
                it->seenAt = now;
            }
        }
    }
    rooms_.erase(std::remove_if(rooms_.begin(), rooms_.end(), [&](const LanRoom& x) { return now - x.seenAt > 4.0; }), rooms_.end());
    return rooms_;
}

void LanBrowser::close() {
    if (s_ >= 0) closeSock(s_);
    s_ = -1;
    rooms_.clear();
}

std::vector<std::string> localAddresses() {
    netInit();
    std::vector<std::string> out;
    auto add = [&](const std::string& a) {
        if (a.empty() || a.rfind("127.", 0) == 0 || a.rfind("169.254.", 0) == 0 || a == "0.0.0.0") return;
        if (std::find(out.begin(), out.end(), a) == out.end()) out.push_back(a);
    };
    // The address the way out goes through (a UDP "connection" sends nothing):
    // to the internet, else to the LAN's usual ranges.
    for (const char* to : {"8.8.8.8", "192.168.0.1", "10.0.0.1", "172.16.0.1"}) {
        const intptr_t s = fromSock(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
        if (s < 0) break;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(53);
        inet_pton(AF_INET, to, &a.sin_addr);
        if (::connect(sockOf(s), reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
            sockaddr_in me{};
            socklen_t n = sizeof me;
            if (getsockname(sockOf(s), reinterpret_cast<sockaddr*>(&me), &n) == 0) add(addrText(reinterpret_cast<sockaddr*>(&me)));
        }
        closeSock(s);
        if (!out.empty()) break;
    }
#if !defined(_WIN32)
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (ifaddrs* i = list; i; i = i->ifa_next)
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) && !(i->ifa_flags & IFF_LOOPBACK))
                add(addrText(i->ifa_addr));
        freeifaddrs(list);
    }
#else
    char host[256] = {};
    if (gethostname(host, sizeof host) == 0) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        addrinfo* list = nullptr;
        if (getaddrinfo(host, nullptr, &hints, &list) == 0) {
            for (addrinfo* ai = list; ai; ai = ai->ai_next) add(addrText(ai->ai_addr));
            freeaddrinfo(list);
        }
    }
#endif
    return out;
}

// -------------------------------------------------------------- room code --

std::string roomCode(const std::string& ipv4, uint16_t port) {
    in_addr a{};
    if (inet_pton(AF_INET, ipv4.c_str(), &a) != 1) return {};
    const uint32_t ip = ntohl(a.s_addr);
    uint64_t v = (uint64_t(ip) << 16) | port;  // 48 bits
    v |= checkOf(v) << 48;                     // the 10 letters' two spare bits: a typo is mostly caught
    std::string s(10, '0');
    for (int i = 9; i >= 0; --i) {
        s[size_t(i)] = kCode[v & 31];
        v >>= 5;
    }
    return s.substr(0, 5) + "-" + s.substr(5);
}

bool parseRoom(const std::string& text0, std::string& host, uint16_t& port) {
    std::string text;
    for (const char c : text0)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') text.push_back(c);
    if (text.empty()) return false;
    // A code: 10 of its letters (a dash anywhere).
    std::string code;
    for (const char c : text)
        if (c != '-') code.push_back(c);
    if (code.size() == 10 && text.find('.') == std::string::npos && text.find(':') == std::string::npos) {
        uint64_t v = 0;
        bool ok = true;
        for (const char c : code) {
            const int d = codeValue(c);
            if (d < 0) ok = false;
            v = (v << 5) | uint64_t(std::max(0, d));
        }
        if (ok) {
            const uint32_t ip = uint32_t((v >> 16) & 0xFFFFFFFFu);
            const uint16_t p = uint16_t(v & 0xFFFF);
            if (((v >> 48) & 3) == checkOf(v & 0xFFFFFFFFFFFFull) && p != 0 && ip != 0) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
                host = buf;
                port = p;
                return true;
            }
        }
        // Shaped as a code ("XXXXX-XXXXX") but not one: a letter typed wrong.
        // (Ten letters with no dash can be a computer's name.)
        if (text.size() == 11 && text[5] == '-') return false;
    }
    auto portOf = [](const std::string& s, uint16_t& out) {
        if (s.empty() || s.size() > 5 || s.find_first_not_of("0123456789") != std::string::npos) return false;
        const long v = std::strtol(s.c_str(), nullptr, 10);
        if (v < 1 || v > 65535) return false;
        out = uint16_t(v);
        return true;
    };
    if (text.front() == '[') {  // [IPv6]:port
        const size_t end = text.find(']');
        if (end == std::string::npos || end < 2) return false;
        host = text.substr(1, end - 1);
        port = kPort;
        if (end + 1 == text.size()) return true;
        return text[end + 1] == ':' && portOf(text.substr(end + 2), port);
    }
    const size_t colon = text.find(':');
    if (colon != std::string::npos && text.find(':', colon + 1) == std::string::npos) {
        host = text.substr(0, colon);
        return !host.empty() && portOf(text.substr(colon + 1), port);
    }
    host = text;  // a name, an IPv4 address or a bare IPv6 one
    port = kPort;
    return true;
}

}  // namespace gh::mp
