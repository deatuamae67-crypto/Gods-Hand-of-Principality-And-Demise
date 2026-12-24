// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// What the game says when it cannot start, or stops when it should not
// (startup_guard.hpp). Kept apart from raylib.h, which does not mix with
// windows.h.
#include "startup_guard.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace gh::startup {

namespace {

std::string gReportPath;  // <user folder>crash.txt
std::string gVersion;     // "Pulseforge Rewrite 3.0.1"
std::string gDetails;     // the computer, once the window is open
bool gReported = false;

#if defined(_WIN32)
std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
#endif

// crash.txt: the version, the computer and what happened; true when written.
bool writeReport(const std::string& what) {
    if (gReported || gReportPath.empty()) return false;
    gReported = true;
    const std::string text = gVersion + " stopped unexpectedly.\n" + what + (gDetails.empty() ? "" : "\n" + gDetails) + "\n";
    std::fputs(text.c_str(), stderr);
#if defined(_WIN32)
    FILE* f = _wfopen(wide(gReportPath).c_str(), L"wb");
#else
    FILE* f = std::fopen(gReportPath.c_str(), "wb");
#endif
    if (!f) return false;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return true;
}

void reportAndSay(const std::string& what) {
    const bool written = writeReport(what);
    fatalMessage(gVersion, gVersion + " stopped unexpectedly.\n\n" + what +
                               (written ? "\n\nThis was written to " + gReportPath + ": please send it in an issue." : ""));
}

[[noreturn]] void onTerminate() {
    std::string what = "An error the game did not expect";
    if (std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::bad_alloc&) {
            what = "Not enough memory (std::bad_alloc)";
        } catch (const std::exception& x) {
            what += std::string(": ") + x.what();
        } catch (...) {
        }
    }
    reportAndSay(what + ".");
    std::abort();
}

#if defined(_WIN32)
const char* exceptionName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "a read or write of memory the game does not have (access violation)";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "an instruction this processor does not have (illegal instruction)";
        case EXCEPTION_PRIV_INSTRUCTION: return "an instruction only the system may run (privileged instruction)";
        case EXCEPTION_STACK_OVERFLOW: return "a stack overflow";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "a division by zero";
        case EXCEPTION_IN_PAGE_ERROR: return "a file that could not be read from the disk (in-page error)";
        case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data";
        case 0xC0000409u: return "a security check that failed (stack buffer overrun)";
        case 0xE06D7363u: return "a C++ exception nothing caught";
        default: return "an exception";
    }
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* ep) {
    const DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    HMODULE mod = nullptr;
    wchar_t modPath[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(addr), &mod))
        GetModuleFileNameW(mod, modPath, MAX_PATH);
    const wchar_t* name = wcsrchr(modPath, L'\\');
    name = name ? name + 1 : modPath;
    char modName[MAX_PATH * 3] = "?";
    WideCharToMultiByte(CP_UTF8, 0, name, -1, modName, int(sizeof modName), nullptr, nullptr);
    char what[1024];
    std::snprintf(what, sizeof what, "Exception 0x%08lX: %s.\nAt %s+0x%llX.", static_cast<unsigned long>(code), exceptionName(code), modName,
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod)));
    reportAndSay(what);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

}  // namespace

void installCrashReport(const std::string& dir, const std::string& version) {
    gReportPath = dir.empty() ? std::string() : dir + "crash.txt";
    gVersion = version;
    std::set_terminate(onTerminate);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(onCrash);
    // No "has stopped working" window of the system's on top of the game's own.
    SetErrorMode(GetErrorMode() | SEM_NOGPFAULTERRORBOX);
#endif
}

void setDetails(const std::string& details) { gDetails = details; }

void fatalMessage(const std::string& title, const std::string& text) {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), text.c_str());
#if defined(_WIN32)
    MessageBoxW(nullptr, wide(text).c_str(), wide(title).c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
#elif defined(__linux__) && !defined(__ANDROID__)
    // A window of the desktop's, when it has zenity or kdialog: started from
    // a file manager, nothing shows the standard error.
    const char* zenity[] = {"zenity", "--error", "--no-markup", "--title", title.c_str(), "--text", text.c_str(), nullptr};
    const char* kdialog[] = {"kdialog", "--title", title.c_str(), "--error", text.c_str(), nullptr};
    for (const char** argv : {zenity, kdialog}) {
        pid_t pid = 0;
        if (posix_spawnp(&pid, argv[0], nullptr, nullptr, const_cast<char* const*>(argv), environ) != 0) continue;
        int status = 0;
        if (waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) != 127) break;
    }
#endif
}

}  // namespace gh::startup
