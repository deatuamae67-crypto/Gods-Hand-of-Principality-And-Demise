// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Running helper programs (ffmpeg, curl) without a console window.
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace gh {

// A program reading what this side writes to its standard input (ffmpeg
// receiving raw video frames). Its output goes to `logFile` ("" = nowhere).
class PipeProcess {
public:
    PipeProcess() = default;
    PipeProcess(const PipeProcess&) = delete;
    PipeProcess& operator=(const PipeProcess&) = delete;
    ~PipeProcess();
    bool start(const std::string& exe, const std::vector<std::string>& args, const std::string& logFile = "");
    bool running() const { return started_; }
    // False once the program is gone (it stopped reading).
    bool write(const void* data, size_t bytes);
    // Closes its input and waits for it to end: its exit code (-1 if it never started).
    int finish();

private:
    bool started_ = false;
#if defined(_WIN32)
    void* process_ = nullptr;
    void* input_ = nullptr;
#else
    int pid_ = -1;
    int input_ = -1;
#endif
};

// Runs exe with args, waits, returns its exit code (-1 if it could not start).
int runProcess(const std::string& exe, const std::vector<std::string>& args);
// As runProcess, asking keepGoing() every 50 ms while the program runs: when
// it says false, the program is stopped and -2 returned (a download the
// player cancelled, or the game closing). Not on phones (-1).
int runProcessWatched(const std::string& exe, const std::vector<std::string>& args, const std::function<bool()>& keepGoing);
// Opens a file or folder with what the system uses for it (a text editor for
// .lua, the file manager for folders), without waiting. False where there is
// no such thing (Android).
bool openWithSystem(const std::string& path);
// exe next to the game or on the PATH, "" if neither runs with `probeArg`.
std::string findProgram(const std::string& baseDir, const std::string& name, const std::string& probeArg = "--version");
// The game starting again (after an update): exe with args (args[0] is the
// program's name, as in main). Linux and macOS: this process becomes it and
// the call does not come back unless it failed. Windows: it starts, and this
// one should end. False if it could not.
bool relaunch(const std::string& exe, const std::vector<std::string>& args);
// The running program's file ("" where the system does not say).
std::string currentExePath();
// exe started on its own (the Rust Editor, issue #238), with args (after
// the program's name), not waited for: it goes on when the game closes. A
// macOS .app opens as the system opens one. False if it could not start, and
// on phones.
bool startDetached(const std::string& exe, const std::vector<std::string>& args);

}  // namespace gh
