// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The computer's own pieces of the game's window (kept apart from raylib.h,
// which does not mix with windows.h):
// - the system's text window (issue #193): Options > System text box types a
//   text in a window of the system's, with its own keys, instead of the
//   game's box - Windows' own (a window of this file's), on Linux zenity's
//   or kdialog's. Phones always ask in theirs (platform.cpp, platform_ios.mm);
// - the title bar dark or light (issue #198, Windows 10 and 11);
// - the screen kept on (issue #199): Windows and Linux (X11) here, Android
//   in platform.cpp.
#include "i18n.hpp"
#include "platform.hpp"

#include <atomic>
#include <mutex>
#include <string>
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
#elif defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
extern char** environ;
#endif

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
extern "C" void* GetWindowHandle(void);  // raylib: the game's window (Windows: its HWND)
#endif

namespace gh::platform {

namespace {
std::atomic<bool> g_systemBox{false};
std::atomic<bool> g_darkBar{false};
}  // namespace

void setSystemTextBox(bool on) { g_systemBox = on; }

#if defined(__ANDROID__) || defined(GH_IOS)

bool textBoxes() { return true; }  // a phone's box comes with its keyboard
void darkTitleBar(bool) {}
#if defined(GH_IOS)
void keepAwake(bool) {}
#endif

#elif defined(_WIN32) || defined(__linux__)

namespace {

// One text window at a time. gen: which askText it answers (resetText
// moves on, so an old window's answer is dropped).
std::mutex g_mu;
TextAsk g_state = TextAsk::Idle;
std::string g_result;
unsigned g_gen = 0;

// One line: its breaks and tabs as spaces.
std::string oneLine(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') continue;
        out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    return out;
}

void finish(unsigned gen, bool ok, const std::string& text) {
    const std::lock_guard<std::mutex> lock(g_mu);
    if (gen != g_gen) return;  // reset meanwhile
    g_state = ok ? TextAsk::Done : TextAsk::Cancelled;
    g_result = ok ? oneLine(text) : std::string();
}

}  // namespace

TextAsk textStatus(std::string* text) {
    const std::lock_guard<std::mutex> lock(g_mu);
    if (g_state == TextAsk::Done && text) *text = g_result;
    return g_state;
}

#if defined(_WIN32)

namespace {

HWND g_box = nullptr;  // the text window while it is open (its thread's)

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// The title bar dark or light (Windows 10 1809 on: attribute 20, before
// 20H1 it was 19). Nothing on older systems.
void setDark(HWND h, bool dark) {
    using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static SetAttr set = [] {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm ? reinterpret_cast<SetAttr>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) : SetAttr(nullptr);
    }();
    if (!set || !h) return;
    const BOOL on = dark ? TRUE : FALSE;
    if (FAILED(set(h, 20, &on, sizeof on))) set(h, 19, &on, sizeof on);
}

struct Box {
    HWND edit = nullptr;
    bool ok = false;
    std::wstring text;
};

LRESULT CALLBACK boxProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Box* b = reinterpret_cast<Box*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
        case WM_NCCREATE:
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<const CREATESTRUCTW*>(l)->lpCreateParams));
            break;
        case WM_COMMAND:
            if (b && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) {
                b->ok = LOWORD(w) == IDOK;
                if (b->ok && b->edit) {
                    const int n = GetWindowTextLengthW(b->edit);
                    std::wstring t(size_t(n) + 1, L'\0');
                    GetWindowTextW(b->edit, t.data(), n + 1);
                    t.resize(size_t(n));
                    b->text = std::move(t);
                }
                DestroyWindow(h);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (b) b->ok = false;
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, m, w, l);
}

// The window, on its own thread: a line saying what to type, the text (in
// as many lines as it takes), OK and Cancel. ENTER keeps it, ESC leaves it.
void runBox(unsigned gen, std::wstring label, std::wstring initial, std::wstring okText, std::wstring cancelText) {
    static const wchar_t* kClass = L"PulseforgeTextBox";
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = boxProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    wc.hIcon = LoadIconW(inst, L"GLFW_ICON");  // the game's icon (its resource script)
    RegisterClassExW(&wc);  // fails harmlessly the second time

    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof ncm;
    HFONT font = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0) ? CreateFontIndirectW(&ncm.lfMessageFont) : nullptr;

    const int cw = S(600), ch = S(196);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, ex = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT r{0, 0, cw, ch};
    AdjustWindowRectEx(&r, style, FALSE, ex);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    // Over the middle of the game's window (or of the screen).
    RECT over{};
    HWND game = static_cast<HWND>(GetWindowHandle());
    if (!game || !GetWindowRect(game, &over)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &over, 0);
    const int x = (over.left + over.right - ww) / 2, y = (over.top + over.bottom - wh) / 2;

    Box box;
    HWND wnd = CreateWindowExW(ex, kClass, L"Pulseforge Rewrite", style, x, y, ww, wh, nullptr, nullptr, inst, &box);
    if (!wnd) {
        if (font) DeleteObject(font);
        finish(gen, false, {});
        return;
    }
    if (g_darkBar) setDark(wnd, true);
    auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int cx, int cy, int w, int h, int id) {
        HWND c = CreateWindowExW(std::wstring(cls) == L"EDIT" ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | st, cx, cy, w, h, wnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
        if (c && font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return c;
    };
    child(L"STATIC", label.c_str(), SS_LEFT | SS_NOPREFIX, S(12), S(12), cw - S(24), S(20), 0);
    box.edit = child(L"EDIT", initial.c_str(), WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, S(12), S(36), cw - S(24),
                     ch - S(36) - S(56), 100);
    const int bw = S(96), bh = S(30), by = ch - S(12) - bh;
    child(L"BUTTON", okText.c_str(), WS_TABSTOP | BS_DEFPUSHBUTTON, cw - S(12) - 2 * bw - S(8), by, bw, bh, IDOK);
    child(L"BUTTON", cancelText.c_str(), WS_TABSTOP | BS_PUSHBUTTON, cw - S(12) - bw, by, bw, bh, IDCANCEL);
    {
        const std::lock_guard<std::mutex> lock(g_mu);
        if (gen != g_gen) {  // reset before it opened
            DestroyWindow(wnd);
            wnd = nullptr;
        } else {
            g_box = wnd;
        }
    }
    if (wnd) {
        ShowWindow(wnd, SW_SHOW);
        SetForegroundWindow(wnd);
        if (box.edit) {
            SetFocus(box.edit);
            SendMessageW(box.edit, EM_SETSEL, 0, -1);  // all of it chosen: what is typed replaces it
        }
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (wnd && msg.message == WM_KEYDOWN && msg.hwnd == box.edit) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (msg.wParam == VK_RETURN) {
                SendMessageW(wnd, WM_COMMAND, IDOK, 0);
                continue;
            }
            if (msg.wParam == VK_ESCAPE) {
                SendMessageW(wnd, WM_COMMAND, IDCANCEL, 0);
                continue;
            }
            if (msg.wParam == VK_TAB) {  // the buttons, not a tab in the text
                SetFocus(GetNextDlgTabItem(wnd, box.edit, (GetKeyState(VK_SHIFT) & 0x8000) != 0));
                continue;
            }
            if (ctrl && msg.wParam == 'A') {  // all of it (older Windows' boxes do not)
                SendMessageW(box.edit, EM_SETSEL, 0, -1);
                continue;
            }
        }
        if (!wnd || !IsWindow(wnd) || !IsDialogMessageW(wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    {
        const std::lock_guard<std::mutex> lock(g_mu);
        g_box = nullptr;
    }
    if (font) DeleteObject(font);
    if (wnd && game && IsWindow(game)) SetForegroundWindow(game);  // the keys back to the game
    finish(gen, box.ok, narrow(box.text));
}

}  // namespace

bool textBoxes() { return g_systemBox; }

bool askText(const std::string& title, const std::string& initial) {
    if (!textBoxes()) return false;
    unsigned gen;
    {
        const std::lock_guard<std::mutex> lock(g_mu);
        if (g_state == TextAsk::Asking) return false;  // one at a time
        gen = ++g_gen;
        g_state = TextAsk::Asking;
        g_result.clear();
    }
    try {
        std::thread(runBox, gen, wide(title), wide(initial), wide(std::string(i18n::tr("OK"))), wide(std::string(i18n::tr("Cancel"))))
            .detach();
    } catch (...) {
        const std::lock_guard<std::mutex> lock(g_mu);
        g_state = TextAsk::Idle;
        return false;
    }
    return true;
}

void resetText() {
    const std::lock_guard<std::mutex> lock(g_mu);
    ++g_gen;
    g_state = TextAsk::Idle;
    g_result.clear();
    if (g_box) PostMessageW(g_box, WM_CLOSE, 0, 0);
}

void darkTitleBar(bool dark) {
    g_darkBar = dark;
    HWND h = static_cast<HWND>(GetWindowHandle());
    if (!h) return;
    setDark(h, dark);
    // Drawn again at once, not at the next time it is chosen.
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RedrawWindow(h, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
}

void keepAwake(bool on) {
    static int was = -1;
    if (int(on) == was) return;
    was = int(on);
    // This thread's: the screen and the system stay on while it says so.
    SetThreadExecutionState(on ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
}

#else  // Linux

namespace {

pid_t g_child = -1;  // the text window's program while it is open

// A program on the PATH ("" when there is none).
std::string onPath(const char* name) {
    const char* p = std::getenv("PATH");
    if (!p) return {};
    const std::string path(p);
    for (size_t b = 0; b <= path.size();) {
        size_t e = path.find(':', b);
        if (e == std::string::npos) e = path.size();
        const std::string dir = e > b ? path.substr(b, e - b) : std::string(".");
        const std::string full = dir + "/" + name;
        if (access(full.c_str(), X_OK) == 0) return full;
        b = e + 1;
    }
    return {};
}

struct Asker {
    std::string exe;
    bool zenity = false;
};

// zenity, else kdialog (both need a screen to show on).
const Asker& asker() {
    static const Asker a = [] {
        Asker r;
        const char* x = std::getenv("DISPLAY");
        const char* wl = std::getenv("WAYLAND_DISPLAY");
        if (!(x && *x) && !(wl && *wl)) return r;
        if (std::string z = onPath("zenity"); !z.empty()) {
            r.exe = z;
            r.zenity = true;
        } else {
            r.exe = onPath("kdialog");
        }
        return r;
    }();
    return a;
}

// zenity's --text is Pango markup.
std::string markupSafe(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

// Waits for the program and reads what it wrote: the text, when OK.
void waitBox(unsigned gen, pid_t pid, int out) {
    std::string text;
    char buf[4096];
    for (;;) {
        const ssize_t n = read(out, buf, sizeof buf);
        if (n > 0) text.append(buf, size_t(n));
        else if (n < 0 && errno == EINTR) continue;
        else break;
    }
    close(out);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    {
        const std::lock_guard<std::mutex> lock(g_mu);
        if (g_child == pid) g_child = -1;
    }
    if (!text.empty() && text.back() == '\n') text.pop_back();
    finish(gen, WIFEXITED(status) && WEXITSTATUS(status) == 0, text);
}

}  // namespace

bool textBoxes() { return g_systemBox && !asker().exe.empty(); }

bool askText(const std::string& title, const std::string& initial) {
    if (!textBoxes()) return false;
    const Asker& a = asker();
    std::vector<std::string> args;
    if (a.zenity) {
        args = {"zenity", "--entry", "--title=Pulseforge Rewrite", "--text=" + markupSafe(title), "--entry-text=" + initial, "--width=640"};
    } else {
        args = {"kdialog", "--title", "Pulseforge Rewrite", "--inputbox", title, initial};
    }
    std::vector<char*> argv;
    for (std::string& s : args) argv.push_back(s.data());
    argv.push_back(nullptr);
    const std::lock_guard<std::mutex> lock(g_mu);
    if (g_state == TextAsk::Asking) return false;  // one at a time
    int fds[2];
    if (pipe(fds) != 0) return false;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, a.exe.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return false;
    }
    const unsigned gen = ++g_gen;
    g_state = TextAsk::Asking;
    g_result.clear();
    g_child = pid;
    try {
        std::thread(waitBox, gen, pid, fds[0]).detach();
    } catch (...) {
        kill(pid, SIGTERM);
        waitpid(pid, nullptr, 0);
        close(fds[0]);
        g_child = -1;
        g_state = TextAsk::Idle;
        return false;
    }
    return true;
}

void resetText() {
    const std::lock_guard<std::mutex> lock(g_mu);
    ++g_gen;
    g_state = TextAsk::Idle;
    g_result.clear();
    if (g_child > 0) kill(g_child, SIGTERM);  // its thread reaps it
}

void darkTitleBar(bool) {}  // the desktop's theme decides

// X11: the screen saver's clock started again every half minute, through
// the libX11 that GLFW opened (Wayland: nothing to do here).
extern "C" void* glfwGetX11Display(void);

void keepAwake(bool on) {
    static double last = -1e9;
    if (!on) return;
    using Reset = int (*)(void*);
    static Reset reset = [] {
        void* x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD);
        if (!x11) x11 = dlopen("libX11.so.6", RTLD_LAZY);
        return x11 ? reinterpret_cast<Reset>(dlsym(x11, "XResetScreenSaver")) : Reset(nullptr);
    }();
    if (!reset) return;
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const double now = double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
    if (now - last < 30.0) return;
    last = now;
    if (void* d = glfwGetX11Display()) {
        reset(d);
        using Flush = int (*)(void*);
        static Flush flush = [] {
            void* x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD);
            return x11 ? reinterpret_cast<Flush>(dlsym(x11, "XFlush")) : Flush(nullptr);
        }();
        if (flush) flush(d);
    }
}

#endif

#else  // macOS: the game's own box; the system leaves the rest alone

bool textBoxes() { return false; }
bool askText(const std::string&, const std::string&) { return false; }
TextAsk textStatus(std::string*) { return TextAsk::Idle; }
void resetText() {}
void darkTitleBar(bool) {}
void keepAwake(bool) {}

#endif

}  // namespace gh::platform
