// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// iPhone and iPad (issue #36: "Add Gods Hand compatibility with iOS"): the
// platform layer as UIKit has it. The game keeps its files in the app's
// Documents folder, which the Files app shows ("On My iPhone > Pulseforge Rewrite"):
// mods are copied there, or picked as zips. Downloads (the mod packs, the
// update check) go through NSURLSession, a line of text through the system's
// alert with its keyboard. raylib draws through SDL with OpenGL ES 2.
#include "platform.hpp"

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <OpenGLES/ES2/gl.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>

#include "SDL.h"
#include "SDL_syswm.h"

// rlgl.h, as CMake patches it for iOS: the framebuffer that stands for 0.
extern "C" unsigned int GhIosDefaultFramebuffer;
// raylib's (raylib.h itself is kept out of this UIKit file): the SDL window.
extern "C" void* GetWindowHandle(void);

#ifndef GH_VERSION
#define GH_VERSION "dev"
#endif

namespace fs = std::filesystem;

namespace {

std::string fromNS(NSString* s) { return s ? std::string(s.UTF8String ? s.UTF8String : "") : std::string(); }
NSString* toNS(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }

UIViewController* rootController() {
    UIViewController* found = nil;
    for (UIWindow* w in UIApplication.sharedApplication.windows)
        if (w.rootViewController && (w.isKeyWindow || !found)) found = w.rootViewController;
    while (found.presentedViewController) found = found.presentedViewController;
    return found;
}

// Copies a folder of the app bundle into dest: every file again when `always`
// (a new version), otherwise only what is missing. False when something
// could not be copied (it is tried again at the next start).
bool copyBundleDir(const fs::path& from, const fs::path& to, bool always) {
    std::error_code ec;
    if (!fs::is_directory(from, ec)) return true;
    bool all = true;
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        const fs::path rel = fs::relative(it->path(), from, e2);
        const fs::path out = to / rel;
        if (it->is_directory(e2)) {
            fs::create_directories(out, e2);
        } else if (always || !fs::exists(out, e2)) {
            fs::create_directories(out.parent_path(), e2);
            e2.clear();
            fs::copy_file(it->path(), out, fs::copy_options::overwrite_existing, e2);
            all = all && !e2;
        }
    }
    return all && !ec;
}

std::atomic<int> g_import{int(gh::platform::Import::Idle)};
std::atomic<int> g_imported{0};
std::atomic<int> g_text{int(gh::platform::TextAsk::Idle)};
std::mutex g_textM;
std::string g_typed;

}  // namespace

// The zips picked in the Files dialog are copied into mods/.
@interface GHZipPicker : NSObject <UIDocumentPickerDelegate>
@property(nonatomic, copy) NSString* modsDir;
@end

@implementation GHZipPicker
- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    g_import = int(gh::platform::Import::Copying);
    int copied = 0;
    NSFileManager* fm = NSFileManager.defaultManager;
    [fm createDirectoryAtPath:self.modsDir withIntermediateDirectories:YES attributes:nil error:nil];
    for (NSURL* url in urls) {
        const BOOL scoped = [url startAccessingSecurityScopedResource];
        NSString* dest = [self.modsDir stringByAppendingPathComponent:url.lastPathComponent];
        [fm removeItemAtPath:dest error:nil];
        if ([fm copyItemAtURL:url toURL:[NSURL fileURLWithPath:dest] error:nil]) ++copied;
        if (scoped) [url stopAccessingSecurityScopedResource];
    }
    g_imported = copied;
    g_import = int(copied > 0 ? gh::platform::Import::Done : gh::platform::Import::Nothing);
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
    g_import = int(gh::platform::Import::Nothing);
}
@end

namespace gh::platform {

bool touchFirst() { return true; }
bool touchEvents() { return false; }  // raylib's own touch points (SDL's finger events)
void takeTouchEvents(std::vector<TouchEvent>&) {}
void log(const std::string& s) { NSLog(@"GodsHand: %s", s.c_str()); }

std::string dataDir() {
    NSArray<NSString*>* dirs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    std::string d = dirs.count > 0 ? fromNS(dirs.firstObject) : std::string();
    if (d.empty()) {
        const char* home = std::getenv("HOME");
        d = std::string(home ? home : ".") + "/Documents";
    }
    if (d.back() != '/') d += '/';
    return d;
}

std::string userDir() { return dataDir(); }

void prepareDataDir(const std::string& base) {
    std::error_code ec;
    for (const char* d : {"mods", "songs", "replays", "saves", "cache"}) fs::create_directories(base + d, ec);
    // The game's own files travel in the app: copied out again once a version.
    const std::string bundle = fromNS(NSBundle.mainBundle.resourcePath);
    if (bundle.empty()) return;
    const std::string stamp = base + "assets/copied-version.txt";
    std::string had;
    if (FILE* f = std::fopen(stamp.c_str(), "rb")) {
        char b[64];
        had.assign(b, std::fread(b, 1, sizeof b, f));
        std::fclose(f);
    }
    const bool fresh = had != GH_VERSION;
    // The game's own files again; songs/ is the player's too: only what is missing.
    bool copied = copyBundleDir(fs::path(bundle) / "assets", fs::path(base) / "assets", fresh);
    copied = copyBundleDir(fs::path(bundle) / "songs", fs::path(base) / "songs", false) && copied;
    copied = copyBundleDir(fs::path(bundle) / "licenses", fs::path(base) / "licenses", fresh) && copied;
    if (fresh || !fs::exists(base + "LICENSE", ec)) {
        ec.clear();
        fs::copy_file(fs::path(bundle) / "LICENSE", base + "LICENSE", fs::copy_options::overwrite_existing, ec);
        copied = copied && !ec;
    }
    if (fresh && copied)  // noted once everything is in: a failure is tried again next time
        if (FILE* f = std::fopen(stamp.c_str(), "wb")) {
            std::fputs(GH_VERSION, f);
            std::fclose(f);
        }
}

void afterWindowInit() {
    UIApplication.sharedApplication.idleTimerDisabled = YES;  // the screen stays on through a song
    // The screen is SDL's framebuffer, not 0: raylib binds this one after drawing
    // into a texture (the game's canvas, every frame), or the screen stays black.
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(static_cast<SDL_Window*>(GetWindowHandle()), &info) && info.subsystem == SDL_SYSWM_UIKIT &&
        info.info.uikit.framebuffer != 0) {
        GhIosDefaultFramebuffer = info.info.uikit.framebuffer;
    } else {
        GLint bound = 0;  // the one SDL bound when it made the context
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
        GhIosDefaultFramebuffer = GLuint(bound);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, GhIosDefaultFramebuffer);
    log("screen framebuffer " + std::to_string(GhIosDefaultFramebuffer));
}

void probeScreen() {
    GLint fb = 0, vp[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_VIEWPORT, vp);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    int lit = 0, seen = 0;
    if (vp[2] > 0 && vp[3] > 0) {
        std::vector<unsigned char> row(size_t(vp[2]) * 4);
        for (int y = vp[1]; y < vp[1] + vp[3]; y += vp[3] / 16 + 1) {
            glReadPixels(vp[0], y, vp[2], 1, GL_RGBA, GL_UNSIGNED_BYTE, row.data());
            for (int x = 0; x < vp[2]; x += 37, ++seen) lit += std::max({row[size_t(x) * 4], row[size_t(x) * 4 + 1], row[size_t(x) * 4 + 2]}) > 24;
        }
    }
    const GLenum err = glGetError();
    auto str = [](GLenum e) { const GLubyte* s = glGetString(e); return s ? std::string(reinterpret_cast<const char*>(s)) : std::string("?"); };
    char line[512];
    std::snprintf(line, sizeof line, "probe: framebuffer %d (status 0x%X, screen's %u), viewport %dx%d at %d,%d, %d of %d pixels lit, GL error 0x%X, %s / %s",
                  int(fb), unsigned(status), GhIosDefaultFramebuffer, vp[2], vp[3], vp[0], vp[1], lit, seen, unsigned(err),
                  str(GL_RENDERER).c_str(), str(GL_VERSION).c_str());
    log(line);
}

void setVsync(bool on) { SDL_GL_SetSwapInterval(on ? 1 : 0); }
void gpuFinish() { glFinish(); }
std::vector<std::string> launchArgs() { return {}; }
std::string publishVideo(const std::string&, const std::string&) { return {}; }
// The app leaving the screen (another app, the Home screen, a call, Control
// Centre) and coming back: as Android's onPause and onResume, so a song
// pauses until the player is ready again (App::frame -> State::onResume).
namespace {
std::atomic<bool> g_background{false}, g_away{false}, g_resumed{false};
void watchLifecycle() {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSNotificationCenter* nc = NSNotificationCenter.defaultCenter;
        [nc addObserverForName:UIApplicationWillResignActiveNotification object:nil queue:nil
                    usingBlock:^(NSNotification* note) {
                        (void)note;
                        g_away = true;
                    }];
        [nc addObserverForName:UIApplicationDidEnterBackgroundNotification object:nil queue:nil
                    usingBlock:^(NSNotification* note) {
                        (void)note;
                        g_background = true;
                        g_away = true;
                    }];
        [nc addObserverForName:UIApplicationDidBecomeActiveNotification object:nil queue:nil
                    usingBlock:^(NSNotification* note) {
                        (void)note;
                        g_background = false;
                        if (g_away.exchange(false)) g_resumed = true;
                    }];
    });
}
}  // namespace

bool inBackground() {
    watchLifecycle();
    return g_background.load();
}
bool takeResumed() {
    watchLifecycle();
    return g_resumed.exchange(false);
}
void rememberVolume(float) {}

std::string displayPath(const std::string& path) {
    const std::string base = dataDir();
    std::string rest = path.rfind(base, 0) == 0 ? path.substr(base.size()) : path;
    return "Files > On My " + fromNS(UIDevice.currentDevice.model) + " > Pulseforge Rewrite" + (rest.empty() ? "" : " > " + rest);
}

bool download(const std::string& url, const std::string& dest, std::string& err, const std::string& range, Transfer* t,
              uint64_t resumeFrom) {
    (void)resumeFrom;  // the whole file each time (NSURLSession's own downloads)
    if (t && t->stop.load()) {
        err = "cancelled";
        return false;
    }
    NSURL* u = [NSURL URLWithString:toNS(url)];
    if (!u) {
        err = "bad address";
        return false;
    }
    NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:u cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:30];
    [req setValue:@"GodsHand" forHTTPHeaderField:@"User-Agent"];
    if (!range.empty()) [req setValue:toNS("bytes=" + range) forHTTPHeaderField:@"Range"];
    __block bool ok = false;
    __block std::string why;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    NSURLSessionDownloadTask* task = [NSURLSession.sharedSession
        downloadTaskWithRequest:req
              completionHandler:^(NSURL* location, NSURLResponse* response, NSError* error) {
                  const NSInteger code = [response isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse*)response).statusCode : 0;
                  if (error) {
                      why = error.code == NSURLErrorNotConnectedToInternet ? "no internet connection" : fromNS(error.localizedDescription);
                  } else if (code < 200 || code >= 300) {
                      why = "the server refused (HTTP " + std::to_string(long(code)) + ")";
                  } else if (!range.empty() && code != 206 && t && t->keep.load()) {
                      why = "no ranges";  // the whole file, not the part asked for (net::Http::getParallel)
                  } else if (location) {
                      // The file is gone once this returns: moved into place now.
                      std::error_code ec;
                      fs::remove(dest, ec);
                      fs::rename(fromNS(location.path), dest, ec);
                      if (ec) {
                          fs::copy_file(fromNS(location.path), dest, fs::copy_options::overwrite_existing, ec);
                      }
                      ok = !ec;
                      if (!ok) why = "cannot write " + dest;
                  }
                  dispatch_semaphore_signal(done);
              }];
    [task resume];
    // CANCEL ends it at once (issue #208); meanwhile its bytes so far (the speed and the time left).
    bool cancelled = false;
    while (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, int64_t(100 * NSEC_PER_MSEC))) != 0) {
        if (t) {
            const int64_t got = task.countOfBytesReceived;
            if (got > 0) t->done = uint64_t(got);
        }
        if (!cancelled && t && t->stop.load()) {
            cancelled = true;
            [task cancel];  // its completion handler runs with NSURLErrorCancelled
        }
    }
    if (cancelled) {
        std::error_code ec;
        fs::remove(dest, ec);
        err = "cancelled";
        return false;
    }
    if (!ok) err = why.empty() ? std::string("download failed") : why;
    return ok;
}

bool openUrl(const std::string& url) {
    NSURL* u = [NSURL URLWithString:toNS(url)];
    if (!u || url.rfind("https://", 0) != 0) return false;
    [UIApplication.sharedApplication openURL:u options:@{} completionHandler:nil];
    return true;
}

// No folder dialog on iOS: the Files app holds the game's folder instead.
std::string pickFolder(const std::string& title) { return pickFolderNative(title); }
std::vector<std::string> pickFiles(const std::string& title, const std::string& pattern) { return pickFilesNative(title, pattern); }
std::vector<std::string> pickedFiles() { return {}; }

bool pickModZips() {
    UIViewController* root = rootController();
    if (!root) return false;
    static GHZipPicker* delegate = [[GHZipPicker alloc] init];
    delegate.modsDir = toNS(dataDir() + "mods");
    UIDocumentPickerViewController* picker =
        [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeZIP ] asCopy:YES];
    picker.allowsMultipleSelection = YES;
    picker.delegate = delegate;
    g_imported = 0;
    g_import = int(Import::Picking);
    [root presentViewController:picker animated:YES completion:nil];
    return true;
}

Import importStatus(int* count) {
    if (count) *count = g_imported.load();
    return Import(g_import.load());
}

void resetImport() {
    g_import = int(Import::Idle);
    g_imported = 0;
}

bool askText(const std::string& title, const std::string& initial) {
    UIViewController* root = rootController();
    if (!root) return false;
    g_text = int(TextAsk::Asking);
    UIAlertController* box = [UIAlertController alertControllerWithTitle:toNS(title) message:nil preferredStyle:UIAlertControllerStyleAlert];
    [box addTextFieldWithConfigurationHandler:^(UITextField* field) {
        field.text = toNS(initial);
        field.clearButtonMode = UITextFieldViewModeWhileEditing;
    }];
    __weak UIAlertController* weakBox = box;
    [box addAction:[UIAlertAction actionWithTitle:@"OK"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction*) {
                                              std::lock_guard<std::mutex> lk(g_textM);
                                              g_typed = fromNS(weakBox.textFields.firstObject.text);
                                              g_text = int(TextAsk::Done);
                                          }]];
    [box addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:^(UIAlertAction*) { g_text = int(TextAsk::Cancelled); }]];
    [root presentViewController:box animated:YES completion:nil];
    return true;
}

TextAsk textStatus(std::string* text) {
    const TextAsk st = TextAsk(g_text.load());
    if (st == TextAsk::Done && text) {
        std::lock_guard<std::mutex> lk(g_textM);
        *text = g_typed;
    }
    return st;
}

void resetText() { g_text = int(TextAsk::Idle); }

}  // namespace gh::platform
