// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Multiplayer's network (issue #206): TCP connections that carry whole
// messages (a 4-byte length, a type, what it says), a listening socket for a
// room, the LAN's rooms heard by UDP broadcast, and the room code (a
// room's IPv4 address and port in 10 letters). Nothing here blocks the game:
// sockets are non-blocking and are read by the room's own threads
// (mp_room.hpp). No raylib here (windows.h and raylib do not mix).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gh::mp {

inline constexpr uint16_t kPort = 47630;      // a room's TCP port (the next 9 when it is taken)
inline constexpr uint16_t kLanPort = 47631;   // where rooms are announced on the LAN (UDP)
inline constexpr uint16_t kProtocol = 1;      // what Hello says; another is turned away
inline constexpr size_t kMaxFrame = 1 << 16;  // the longest message taken

// Seconds of a clock that only goes forward (the rooms' and the songs' start times).
double steadyNow();

// A message's bytes, little-endian.
struct Writer {
    std::string b;
    Writer& u8(uint8_t v);
    Writer& u16(uint16_t v);
    Writer& u32(uint32_t v);
    Writer& u64(uint64_t v);
    Writer& f32(float v);
    Writer& str(std::string_view s, size_t max = 4096);  // a 2-byte length, then the bytes (cut at max)
    Writer& raw(std::string_view s);
};
struct Reader {
    std::string_view s;
    size_t at = 0;
    bool ok = true;  // false once it read past the end
    explicit Reader(std::string_view v) : s(v) {}
    uint8_t u8();
    uint16_t u16();
    uint32_t u32();
    uint64_t u64();
    float f32();
    std::string str(size_t max = 4096);
    std::string rest();  // what is left
};

// Once, before any socket (Windows: WSAStartup).
void netInit();

// A TCP connection carrying whole messages: [u32 length][u8 type][payload].
class Conn {
public:
    explicit Conn(intptr_t socket);
    ~Conn();
    Conn(const Conn&) = delete;
    Conn& operator=(const Conn&) = delete;
    bool open() const { return s_ >= 0; }
    void close();
    // Queued, then written as the socket takes it (flush()).
    void send(uint8_t type, std::string_view payload);
    // Writes what is queued; false when the connection is gone.
    bool flush();
    // Reads what came: complete messages into `out`. False when the
    // connection ended (closed, broken, or a message too long).
    bool pump(std::vector<std::pair<uint8_t, std::string>>& out);
    size_t queued() const { return out_.size() - outAt_; }
    const std::string& peer() const { return peer_; }  // "1.2.3.4" (or the IPv6 one)
    intptr_t socket() const { return s_; }

private:
    intptr_t s_ = -1;
    std::string in_, out_;
    size_t outAt_ = 0;
    std::string peer_;
};

// A room's listening socket (every address of the device, IPv4).
class Listener {
public:
    ~Listener();
    bool listen(uint16_t port, std::string& err);
    std::unique_ptr<Conn> accept();  // null when none is waiting
    void close();
    bool open() const { return s_ >= 0; }
    uint16_t port() const { return port_; }
    intptr_t socket() const { return s_; }

private:
    intptr_t s_ = -1;
    uint16_t port_ = 0;
};

// A connection to host:port (a name, an IPv4 or IPv6 address), at most
// timeoutMs to make it; blocks (a room's thread calls it).
std::unique_ptr<Conn> connectTo(const std::string& host, uint16_t port, int timeoutMs, std::string& err);

// Waits until one of the sockets has something to read (or `ms` pass).
void waitReadable(const std::vector<intptr_t>& sockets, int ms);

// The LAN's rooms (issue #206): a room says itself every second by UDP
// broadcast ("PFRW", protocol, port, players, name); the multiplayer screen
// lists those it heard in the last 4 s.
struct LanRoom {
    std::string address;  // its IPv4
    uint16_t port = 0;
    std::string name;
    int players = 0;
    double seenAt = 0;
};
class LanBeacon {
public:
    ~LanBeacon();
    bool open();
    // Once a second is enough; `to`: one address instead of the whole LAN (the tests).
    void say(uint16_t port, const std::string& name, int players, const char* to = nullptr);
    void close();

private:
    intptr_t s_ = -1;
};
class LanBrowser {
public:
    ~LanBrowser();
    bool open();
    // What came since the last call, rooms older than 4 s dropped.
    const std::vector<LanRoom>& poll();
    void close();
    bool open_() const { return s_ >= 0; }

private:
    intptr_t s_ = -1;
    std::vector<LanRoom> rooms_;
};

// This device's IPv4 addresses on its networks (not 127.x), the LAN's first.
std::vector<std::string> localAddresses();

// A room's code: its IPv4 address and port as 10 letters and digits
// ("K3D9M-2QX7A", Crockford's: no I, L, O or U; typed, O is read as 0, I and
// L as 1, U as V), with 2 bits that catch most typos.
std::string roomCode(const std::string& ipv4, uint16_t port);
// A code, "address", "address:port" or "[ipv6]:port" into the host and port to connect to.
bool parseRoom(const std::string& text, std::string& host, uint16_t& port);

}  // namespace gh::mp
