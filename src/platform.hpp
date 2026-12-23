// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// What differs between desktop and Android: where the game keeps its files,
// what to do when the app goes to the background, and how files are
// downloaded. On desktop most of these do nothing.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace gh::platform {

constexpr bool kAndroid =
#if defined(__ANDROID__)
    true;
#else
    false;
#endif
// iPhone and iPad (GH_IOS: CMake's iOS build).
constexpr bool kIOS =
#if defined(GH_IOS)
    true;
#else
    false;
#endif
// A phone or tablet: the game owns the whole screen, has no window to move,
// runs no other programs and keeps its files in the app's own folder.
constexpr bool kMobile = kAndroid || kIOS;

// The system the game was built for, as people call it.
constexpr const char* kName =
#if defined(__ANDROID__)
    "Android";
#elif defined(GH_IOS)
    "iOS";
#elif defined(_WIN32) && defined(GH_WINDOWS_LEGACY)
    "Windows Vista";  // the 32-bit, OpenGL 2.1 build (Vista and later)
#elif defined(_WIN32) && defined(GH_WINDOWS_7)
    "Windows 7";  // the 64-bit build for Windows 7 (issue #100)
#elif defined(_WIN32)
    "Windows";
#elif defined(__APPLE__)
    "macOS";
#else
    "Linux";
#endif

// Touch-first device (no keyboard assumed): menus get the on-screen pad.
bool touchFirst();

// Android: every touch since the last call, in order, with the moment it
// happened (nowSec() clock), so a quick tap between two polls is not lost.
struct TouchEvent {
    enum Kind { Down, Move, Up, Cancel } kind;
    int id;
    float x, y;  // window pixels
    double t;
};
bool touchEvents();  // true where takeTouchEvents() is the source of touches
void takeTouchEvents(std::vector<TouchEvent>& out);  // appends

// Android log ("GodsHand" tag); nothing elsewhere.
void log(const std::string& s);

// Android: the app's storage folder (ends with '/'), "" on desktop.
std::string dataDir();
// Where settings, scores, script save data and replays live, apart from the
// game's own folder (which an update replaces): %APPDATA%/GodsHand/ on
// Windows, ~/Library/Application Support/GodsHand/ on macOS,
// $XDG_DATA_HOME/GodsHand/ or ~/.local/share/GodsHand/ on Linux, the app's
// folder on Android. Ends with '/'; "" when the system does not say.
std::string userDir();
// Android, Options > Storage type (#104): 0 Data, the app's own folder
// (Android/data/...), or 1 External, .PulseforgeRewrite in the phone's own
// storage where any file manager reaches it (All files access needed). The
// choice is kept in the app's own folder and taken at the next start;
// storageType() is the one in use. Nothing elsewhere.
std::string externalStorageDir();
int storageChoice();
bool setStorageChoice(int type);
int storageType();
bool storageAccess();
void askStorageAccess();  // opens the system's All files access page
// Voice chat (issue #206): may the microphone be used (Android: the system
// asks the player when `ask`; elsewhere yes); and MULTIPLAYER hearing the
// rooms on the network (Android: Wi-Fi keeps broadcasts while on).
bool micAllowed(bool ask);
void lanListen(bool on);
// Android: copies the fonts and other files packed in the APK into base.
void prepareDataDir(const std::string& base);
// Android: keep the screen on and mute the game while it is in the background.
void afterWindowInit();
#if defined(GH_IOS)
// iOS: logs what the frame drawn but not yet shown holds (lit pixels, the
// framebuffer, its viewport and status), and the OpenGL ES in use.
void probeScreen();
#endif
// Wait for the screen's refresh (on) or present frames as soon as they are
// ready (off). Applied at once; Android asks EGL for it.
void setVsync(bool on);
// Waits until the graphics card has done everything asked so far (glFinish).
void gpuFinish();
// Android: options for the game given to the intent that started it
// ("--es args ..."), as if typed after the program's name. Empty elsewhere.
std::vector<std::string> launchArgs();
// Rendering mode on Android: copies the video into Movies/GodsHand (Android
// 10+). Where it went, as the player would say it, or "" (it stays put).
std::string publishVideo(const std::string& path, const std::string& name);
// The player picks a folder. Desktop: the system's dialog (blocking); its
// path comes back ("" if cancelled). Android: the system folder picker
// opens and the files the Psych Engine interface needs are copied into
// <data folder>/psych-ui/ in the background (follow importStatus); "" comes back.
std::string pickFolder(const std::string& title);
std::string pickFolderNative(const std::string& title);  // folder_picker.cpp
// The player picks files, several at once ("*.json"). Desktop: the system's
// dialog (blocking); their paths come back (none if cancelled or there is no
// dialog). Android: the system picker opens and the chosen files are copied
// into <data folder>/merge/ in the background (follow importStatus, then
// pickedFiles); none come back.
std::vector<std::string> pickFiles(const std::string& title, const std::string& pattern);
std::vector<std::string> pickFilesNative(const std::string& title, const std::string& pattern);  // folder_picker.cpp
std::vector<std::string> pickedFiles();  // Android: what the last pickFiles copied
bool inBackground();
bool takeResumed();             // true once after the app comes back
void rememberVolume(float v);   // master volume to restore after the background
// Path shown to the player for a folder inside base (e.g. "Android/data/.../mods").
std::string displayPath(const std::string& path);

// A download's stop and how far it is, shared with the screen that shows it
// (here and net::Http::get).
struct Transfer {
    std::atomic<bool> stop{false};   // set from any thread: the download ends soon after (it fails)
    std::atomic<uint64_t> done{0};   // bytes in its file so far
    std::atomic<uint64_t> total{0};  // its whole size, when known (0: not known)
    // A range download that fails keeps the bytes that came (all good ones,
    // from the range's start), and a server that sends the whole file
    // instead of the range fails it ("no ranges"): net::Http::getParallel's pieces.
    std::atomic<bool> keep{false};
    std::atomic<int> streams{0};  // connections downloading it at once (getParallel)
    std::atomic<int> waiting{0};  // >0: the connection was lost; seconds spent trying it again
    // With stop: what came is thrown away (the player's CANCEL, issue #208),
    // so nothing is put together into the .part first.
    std::atomic<bool> discard{false};
};

// HTTPS download to a file. Android only (through java.net); desktop uses curl
// (net.hpp). range: "first-last" or "-n" bytes ("" = the whole file).
// resumeFrom: the bytes dest has already, asked for from there and added to
// it (a server that sends the whole file again has it written anew).
bool download(const std::string& url, const std::string& dest, std::string& err, const std::string& range = "",
              Transfer* t = nullptr, uint64_t resumeFrom = 0);

// A web page or download link in the system's browser. False when none
// could open it.
bool openUrl(const std::string& url);

// Android: the system file picker copies the chosen mod zips into mods/.
enum class Import { Idle, Picking, Copying, Done, Nothing };
bool pickModZips();               // false if the picker cannot be shown
Import importStatus(int* count);  // count: zips copied (when Done)
void resetImport();

// A line of text from the player in a window of the system's (follow
// textStatus): phones' box with the on-screen keyboard; on Windows and Linux
// (zenity or kdialog) while Options > System text box is on (issue #193).
// False when there is none: the game's own box takes the keys then.
enum class TextAsk { Idle, Asking, Done, Cancelled };
bool askText(const std::string& title, const std::string& initial);
TextAsk textStatus(std::string* text);  // text: what was typed (when Done)
void resetText();
void setSystemTextBox(bool on);  // Options > System text box (the App, every frame)
bool textBoxes();                // askText would show a window now
// The window's title bar dark or light (issue #198: Windows 10 and 11).
void darkTitleBar(bool dark);
// The screen kept from sleeping while on (issue #199): Windows, Linux (X11)
// and Android; called every frame.
void keepAwake(bool on);

}  // namespace gh::platform
