// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Multiplayer rooms (issue #206). A room is a Server: the host's game runs
// one on a thread (and joins it as a player), or `godshand --mp-server`
// runs one alone (a computer that only keeps the room). Each player is a
// Client, whose thread talks to the room. The room keeps who is in it, the
// song its host picked, who is ready and has that song, the chat, the live
// scores of the song being played, and passes each player's voice to the
// others; it sets the song's start for everyone (each player's clock set to
// the room's by its pings), so the countdowns begin together.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mp_net.hpp"

namespace gh::mp {

// Message types (each: [u32 length][u8 type][payload], little-endian).
enum Msg : uint8_t {
    kHello = 1,  // player: u16 protocol, str name, str password, u64 host key (0: none)
    kWelcome,    // room: u32 your id, str room name
    kReject,     // room: str why (then it closes)
    kLobby,      // room: the players, the song picked
    kReady,      // player: u8 ready
    kPick,       // host: str song id, str title, str difficulty, f32 rate
    kHasSong,    // player: u32 pick, u8 has it
    kStart,      // host: the song starts for the players who have it
    kStartAt,    // room: u32 pick, u64 room ms when the countdown begins
    kPing,       // player: u64 its ms, u16 last round trip ms
    kPong,       // room: u64 the player's ms, u64 room ms
    kChat,       // player: str text
    kChatOf,     // room: u32 from (0: the room itself), str name, str text
    kScore,      // player: str score, str misses, f32 accuracy, u32 combo, f32 how far, u8 0 playing / 1 finished / 2 left
    kScoreOf,    // room: u32 id, then as kScore
    kVoice,      // player: its voice (voice.hpp's frame)
    kVoiceOf,    // room: u32 id, the frame
    kKick,       // host: u32 id
    kAbort,      // host, then room: the song stopped for everyone
};

inline constexpr int kMaxPlayers = 16;

struct Player {
    uint32_t id = 0;
    std::string name;
    bool host = false, ready = false, inSong = false;
    int hasSong = -1;  // -1: not said yet; 0 no; 1 yes
    int pingMs = -1;
    // The song being played: its score and misses as digits (any size), the
    // accuracy (%), combo, how far (0-1), and 0 playing / 1 finished / 2 left.
    std::string score = "0", misses = "0";
    float acc = 0, progress = 0;
    uint32_t combo = 0;
    int songState = 0;
    double voiceAt = -10;  // when its voice came last (steadyNow; the player's side)
};
struct SongPick {
    std::string songId, title, diff;
    float rate = 1;
    uint32_t seq = 0;  // one more each pick (0: none yet)
};
struct ChatLine {
    uint32_t from = 0;  // 0: the room says it
    std::string name, text;
};

// A name as the room shows it: 1-24 letters, no control characters.
std::string cleanName(const std::string& s, size_t max = 24);

class Server {
public:
    Server() = default;
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    // A room on `port` (the next 9 when it is taken), said on the LAN.
    bool start(uint16_t port, const std::string& roomName, const std::string& password, std::string& err);
    void stop();
    bool running() const { return running_.load(); }
    uint16_t port() const { return port_; }
    uint64_t hostKey() const { return hostKey_; }  // the host's own player claims the room with it
    int players() const { return players_.load(); }
    // godshand --mp-server: what happened, a line at a time (joins, leaves, chat).
    std::vector<std::string> takeLog();

    struct Peer;

private:
    void run();
    std::thread thread_;
    std::atomic<bool> running_{false}, stop_{false};
    std::atomic<int> players_{0};
    uint16_t port_ = 0;
    uint64_t hostKey_ = 0;
    std::string name_, password_;
    Listener listener_;
    std::mutex logM_;
    std::vector<std::string> log_;
};

class Client {
public:
    Client() = default;
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    enum class Status { Idle, Connecting, InRoom, Failed, Closed };
    // Joins the room at host:port (on its own thread); hostKey: the room this game runs.
    void connect(const std::string& host, uint16_t port, const std::string& name, const std::string& password,
                 uint64_t hostKey = 0);
    void leave();
    Status status() const;
    std::string error() const;
    bool inRoom() const { return status() == Status::InRoom; }

    struct View {
        uint32_t me = 0;
        std::string room;
        std::vector<Player> players;
        SongPick song;
        bool host = false;
        int pingMs = -1;
    };
    View view() const;
    const Player* findIn(const View& v, uint32_t id) const;
    // The last `n` lines of the chat, and how many came in all (a new one: more).
    std::vector<ChatLine> chat(size_t n = 60) const;
    uint64_t chatCount() const;

    void setReady(bool ready);
    void pick(const SongPick& song);  // host
    void hasSong(uint32_t seq, bool has);
    void start();  // host
    void abort();  // host
    void kick(uint32_t id);  // host
    void say(const std::string& text);
    void score(const std::string& score, const std::string& misses, float acc, uint32_t combo, float progress, int state);
    void voice(const std::string& frame);
    // The others' voice frames as they came.
    bool takeVoice(uint32_t& from, std::string& frame);
    // The song's start the room set (steadyNow() seconds here), once.
    bool takeStart(SongPick& song, double& at);
    bool takeAbort();
    // The room's clock in this one's seconds.
    double roomToLocal(uint64_t roomMs) const;

private:
    void run(std::string host, uint16_t port, std::string name, std::string password, uint64_t hostKey);
    void queue(uint8_t type, std::string payload);
    void handle(uint8_t type, const std::string& payload);

    std::thread thread_;
    std::atomic<bool> stop_{false};
    mutable std::mutex m_;
    Status status_ = Status::Idle;
    std::string error_;
    View view_;
    std::deque<ChatLine> chat_;
    uint64_t chatCount_ = 0;
    std::vector<std::pair<uint8_t, std::string>> out_;
    std::deque<std::pair<uint32_t, std::string>> voiceIn_;
    bool startPending_ = false, abortPending_ = false;
    SongPick startSong_;
    double startAt_ = 0;
    // The room's clock: its ms minus ours, from the ping with the shortest round trip.
    double offsetMs_ = 0, bestRtt_ = 1e9;
    int lastRtt_ = -1;
};

// The game's own: the room it hosts, and its player.
Server& hostServer();
Client& client();

// godshand --mp-server [port] [--mp-name <name>] [--mp-password <pw>]: a room
// with no game window, until the process is stopped. Returns its exit code.
int runDedicated(int argc, char** argv);

}  // namespace gh::mp
