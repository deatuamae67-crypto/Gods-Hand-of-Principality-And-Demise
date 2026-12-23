// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "platform.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#include "common.hpp"
#include "raylib.h"

#if defined(__ANDROID__)
#include <android/asset_manager.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/window.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <time.h>

extern "C" struct android_app* GetAndroidApp(void);  // raylib, rcore_android.c
#elif defined(_WIN32)
extern "C" __declspec(dllimport) void __stdcall glFinish(void);  // opengl32, which raylib links
#else
extern "C" void glFinish(void);  // libGL / the OpenGL framework, which raylib links
#endif

namespace gh::platform {

namespace fs = std::filesystem;

#if defined(__ANDROID__)

#ifndef GH_VERSION
#define GH_VERSION "dev"  // set by CMake from project(VERSION)
#endif

namespace {

void logInfo(const std::string& s) { __android_log_print(ANDROID_LOG_INFO, "GodsHand", "%s", s.c_str()); }

std::atomic<bool> g_background{false}, g_resumed{false};
std::atomic<float> g_volume{0.8f};
void (*g_raylibCmd)(android_app*, int32_t) = nullptr;
int32_t (*g_raylibInput)(android_app*, AInputEvent*) = nullptr;
std::vector<TouchEvent> g_touches;  // filled and read on the game thread

// Touch events carry their time in the CLOCK_MONOTONIC base: move it to nowSec().
double eventTime(int64_t ns) {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const double now = nowSec();
    const double ago = double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9 - double(ns) * 1e-9;
    return now - std::clamp(ago, 0.0, 1.0);
}

int32_t onInputEvent(android_app* app, AInputEvent* ev) {
    const int32_t handled = g_raylibInput ? g_raylibInput(app, ev) : 0;
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION) return handled;
    const int32_t src = AInputEvent_getSource(ev);
    if ((src & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN && (src & AINPUT_SOURCE_MOUSE) != AINPUT_SOURCE_MOUSE)
        return handled;
    const int32_t action = AMotionEvent_getAction(ev);
    const size_t idx = size_t((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    const double t = eventTime(AMotionEvent_getEventTime(ev));
    auto push = [&](TouchEvent::Kind k, size_t i) {
        g_touches.push_back({k, int(AMotionEvent_getPointerId(ev, i)), AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i), t});
    };
    switch (action & AMOTION_EVENT_ACTION_MASK) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN: push(TouchEvent::Down, idx); break;
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP: push(TouchEvent::Up, idx); break;
        case AMOTION_EVENT_ACTION_MOVE:
            for (size_t i = 0; i < AMotionEvent_getPointerCount(ev); ++i) push(TouchEvent::Move, i);
            break;
        case AMOTION_EVENT_ACTION_CANCEL: g_touches.push_back({TouchEvent::Cancel, -1, 0, 0, t}); break;
        default: break;
    }
    if (g_touches.size() > 4096) g_touches.erase(g_touches.begin(), g_touches.begin() + 2048);
    return handled;
}

// raylib opens files through the APK's assets and then <internal data path>/<name>,
// even for absolute paths, so fonts and audio in the game folder would not load:
// plain stdio instead.
unsigned char* loadFileData(const char* fileName, int* size) {
    *size = 0;
    FILE* f = std::fopen(fileName, "rb");
    if (!f) return nullptr;
    std::vector<unsigned char> buf;
    unsigned char tmp[1 << 16];
    size_t n;
    while ((n = std::fread(tmp, 1, sizeof tmp, f)) > 0) buf.insert(buf.end(), tmp, tmp + n);
    std::fclose(f);
    auto* out = static_cast<unsigned char*>(std::malloc(std::max<size_t>(1, buf.size())));
    if (!out) return nullptr;
    if (!buf.empty()) std::memcpy(out, buf.data(), buf.size());
    *size = int(buf.size());
    return out;
}

char* loadFileText(const char* fileName) {
    int size = 0;
    unsigned char* d = loadFileData(fileName, &size);
    if (!d) return nullptr;
    auto* text = static_cast<char*>(std::realloc(d, size_t(size) + 1));
    if (!text) {
        std::free(d);
        return nullptr;
    }
    text[size] = 0;
    return text;
}

bool saveFileData(const char* fileName, void* data, int size) {
    FILE* f = std::fopen(fileName, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data, 1, size_t(size), f) == size_t(size);
    return std::fclose(f) == 0 && ok;
}

bool saveFileText(const char* fileName, char* text) { return saveFileData(fileName, text, int(std::strlen(text))); }

void onAppCmd(android_app* app, int32_t cmd) {
    if (g_raylibCmd) g_raylibCmd(app, cmd);
    switch (cmd) {
        case APP_CMD_LOST_FOCUS:
        case APP_CMD_PAUSE:
        case APP_CMD_STOP:
            if (!g_background.exchange(true)) SetMasterVolume(0.0f);
            break;
        case APP_CMD_GAINED_FOCUS:
            if (g_background.exchange(false)) {
                SetMasterVolume(g_volume.load());
                g_resumed = true;
            }
            break;
        default: break;
    }
}

// Copies one folder of the APK's assets (files only) into dest: a file there
// of the same size is kept unless `always` (a new version of the game).
// False when a file could not be copied (it is tried again next time).
bool copyAssetDir(AAssetManager* mgr, const std::string& dir, const std::string& dest, bool always) {
    AAssetDir* d = AAssetManager_openDir(mgr, dir.c_str());
    if (!d) return true;  // nothing of it in this APK
    bool all = true;
    std::error_code ec;
    fs::create_directories(dest, ec);
    while (const char* name = AAssetDir_getNextFileName(d)) {
        const std::string rel = dir + "/" + name;
        AAsset* a = AAssetManager_open(mgr, rel.c_str(), AASSET_MODE_STREAMING);
        if (!a) {
            all = false;
            continue;
        }
        const off_t len = AAsset_getLength(a);
        const std::string out = dest + name;
        std::error_code e2;
        if (!always && fs::exists(out, e2) && off_t(fs::file_size(out, e2)) == len) {
            AAsset_close(a);
            continue;
        }
        bool ok = false;
        if (FILE* f = std::fopen((out + ".part").c_str(), "wb")) {
            char buf[1 << 16];
            int n;
            ok = true;
            while ((n = AAsset_read(a, buf, sizeof buf)) > 0) ok = ok && std::fwrite(buf, 1, size_t(n), f) == size_t(n);
            ok = std::fclose(f) == 0 && ok && n == 0;
            if (ok) fs::rename(out + ".part", out, e2);
            ok = ok && !e2;
            logInfo("copied " + rel + (ok ? "" : " (failed)"));
        }
        all = all && ok;
        AAsset_close(a);
    }
    AAssetDir_close(d);
    return all;
}

// JNI helpers for the downloader.
struct Jni {
    JNIEnv* env = nullptr;
    bool attached = false;
    JavaVM* vm = nullptr;
    Jni() {
        android_app* app = GetAndroidApp();
        if (!app || !app->activity) return;
        vm = app->activity->vm;
        if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED) {
            if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) env = nullptr;
            else attached = true;
        }
    }
    ~Jni() {
        if (attached) vm->DetachCurrentThread();
    }
    // True (and the exception cleared) if the last call threw.
    bool failed(std::string& err, const char* what) {
        if (!env->ExceptionCheck()) return false;
        jthrowable ex = env->ExceptionOccurred();
        env->ExceptionClear();
        err = what;
        if (ex) {
            jclass c = env->FindClass("java/lang/Throwable");
            jmethodID m = c ? env->GetMethodID(c, "toString", "()Ljava/lang/String;") : nullptr;
            if (m) {
                auto s = static_cast<jstring>(env->CallObjectMethod(ex, m));
                if (!env->ExceptionCheck() && s) {
                    const char* u = env->GetStringUTFChars(s, nullptr);
                    err += std::string(": ") + u;
                    env->ReleaseStringUTFChars(s, u);
                }
                env->ExceptionClear();
            }
        }
        return true;
    }
};

// GameActivity (android/java): a static int field and an instance method.
jclass activityClass(JNIEnv* env) {
    android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->clazz) return nullptr;
    return env->GetObjectClass(app->activity->clazz);
}

std::string staticString(const char* name) {
    Jni j;
    if (!j.env) return {};
    jclass cls = activityClass(j.env);
    if (!cls) return {};
    std::string out;
    if (jfieldID f = j.env->GetStaticFieldID(cls, name, "Ljava/lang/String;")) {
        if (auto s = static_cast<jstring>(j.env->GetStaticObjectField(cls, f))) {
            const char* u = j.env->GetStringUTFChars(s, nullptr);
            if (u) out = u;
            j.env->ReleaseStringUTFChars(s, u);
            j.env->DeleteLocalRef(s);
        }
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return out;
}

int staticInt(const char* name, int fallback) {
    Jni j;
    if (!j.env) return fallback;
    jclass cls = activityClass(j.env);
    if (!cls) return fallback;
    jfieldID f = j.env->GetStaticFieldID(cls, name, "I");
    int v = fallback;
    if (f) v = j.env->GetStaticIntField(cls, f);
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return v;
}

}  // namespace

bool touchFirst() { return true; }
bool touchEvents() { return true; }

void takeTouchEvents(std::vector<TouchEvent>& out) {
    out.insert(out.end(), g_touches.begin(), g_touches.end());
    g_touches.clear();
}

void log(const std::string& s) { logInfo(s); }

bool openUrl(const std::string& url) {
    Jni j;
    if (!j.env) return false;
    jclass cls = activityClass(j.env);
    if (!cls) return false;
    jmethodID m = j.env->GetMethodID(cls, "openUrl", "(Ljava/lang/String;)Z");
    bool r = false;
    if (m) {
        jstring ju = j.env->NewStringUTF(url.c_str());
        r = j.env->CallBooleanMethod(GetAndroidApp()->activity->clazz, m, ju) == JNI_TRUE;
        std::string err;
        if (j.failed(err, "browser")) r = false;
        j.env->DeleteLocalRef(ju);
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return r;
}

bool pickModZips() {
    Jni j;
    if (!j.env) return false;
    jclass cls = activityClass(j.env);
    if (!cls) return false;
    jmethodID m = j.env->GetMethodID(cls, "pickModZips", "()V");
    bool ok = false;
    if (m) {
        j.env->CallVoidMethod(GetAndroidApp()->activity->clazz, m);
        std::string err;
        ok = !j.failed(err, "file picker");
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return ok;
}

std::vector<std::string> pickFiles(const std::string&, const std::string&) {
    Jni j;
    if (!j.env) return {};
    jclass cls = activityClass(j.env);
    if (!cls) return {};
    if (jmethodID m = j.env->GetMethodID(cls, "pickChartFiles", "()V")) {
        j.env->CallVoidMethod(GetAndroidApp()->activity->clazz, m);
        std::string err;
        j.failed(err, "file picker");
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return {};
}

std::vector<std::string> pickedFiles() {
    std::vector<std::string> out;
    const std::string all = staticString("pickedFiles");
    size_t b = 0;
    while (b < all.size()) {
        size_t e = all.find('\n', b);
        if (e == std::string::npos) e = all.size();
        if (e > b) out.push_back(all.substr(b, e - b));
        b = e + 1;
    }
    return out;
}

std::string pickFolder(const std::string&) {
    Jni j;
    if (!j.env) return {};
    jclass cls = activityClass(j.env);
    if (!cls) return {};
    if (jmethodID m = j.env->GetMethodID(cls, "pickPsychFolder", "()V")) {
        j.env->CallVoidMethod(GetAndroidApp()->activity->clazz, m);
        std::string err;
        j.failed(err, "folder picker");
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return {};
}

Import importStatus(int* count) {
    const int s = staticInt("importState", 0);
    if (count) *count = staticInt("importCount", 0);
    return s >= 0 && s <= 4 ? Import(s) : Import::Idle;
}

void resetImport() {
    Jni j;
    if (!j.env) return;
    jclass cls = activityClass(j.env);
    if (!cls) return;
    if (jfieldID f = j.env->GetStaticFieldID(cls, "importState", "I")) j.env->SetStaticIntField(cls, f, 0);
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
}

bool askText(const std::string& title, const std::string& initial) {
    Jni j;
    if (!j.env) return false;
    jclass cls = activityClass(j.env);
    if (!cls) return false;
    bool ok = false;
    if (jmethodID m = j.env->GetMethodID(cls, "askText", "(Ljava/lang/String;Ljava/lang/String;)V")) {
        jstring t = j.env->NewStringUTF(title.c_str()), v = j.env->NewStringUTF(initial.c_str());
        j.env->CallVoidMethod(GetAndroidApp()->activity->clazz, m, t, v);
        j.env->DeleteLocalRef(t);
        j.env->DeleteLocalRef(v);
        std::string err;
        ok = !j.failed(err, "text box");
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return ok;
}

TextAsk textStatus(std::string* text) {
    const int s = staticInt("textState", 0);
    if (s == 2 && text) *text = staticString("textResult");
    return s >= 0 && s <= 3 ? TextAsk(s) : TextAsk::Idle;
}

void resetText() {
    Jni j;
    if (!j.env) return;
    jclass cls = activityClass(j.env);
    if (!cls) return;
    if (jfieldID f = j.env->GetStaticFieldID(cls, "textState", "I")) j.env->SetStaticIntField(cls, f, 0);
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
}

namespace {

// The app's own folder (Android/data/<package>/files), where the storage
// choice itself is kept.
std::string appDir() {
    android_app* app = GetAndroidApp();
    const char* p = app && app->activity ? app->activity->externalDataPath : nullptr;
    std::string s = p ? p : "";
    std::error_code ec;
    if (!s.empty()) fs::create_directories(s, ec);
    if (s.empty() || ec) s = app && app->activity && app->activity->internalDataPath ? app->activity->internalDataPath : ".";
    if (s.back() != '/') s += '/';
    return s;
}

int gStorageInUse = 0;

void setStaticString(const char* name, const std::string& v) {
    Jni j;
    if (!j.env) return;
    jclass cls = activityClass(j.env);
    if (!cls) return;
    if (jfieldID f = j.env->GetStaticFieldID(cls, name, "Ljava/lang/String;")) {
        jstring js = j.env->NewStringUTF(v.c_str());
        j.env->SetStaticObjectField(cls, f, js);
        j.env->DeleteLocalRef(js);
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
}

bool callBool(const char* method) {
    Jni j;
    if (!j.env) return false;
    jclass cls = activityClass(j.env);
    if (!cls) return false;
    bool r = false;
    if (jmethodID m = j.env->GetMethodID(cls, method, "()Z")) {
        r = j.env->CallBooleanMethod(GetAndroidApp()->activity->clazz, m) == JNI_TRUE;
        std::string err;
        if (j.failed(err, method)) r = false;
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return r;
}

// Can the game write there (All files access given)?
bool writable(const std::string& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return false;
    const std::string probe = dir + ".write-test";
    FILE* f = std::fopen(probe.c_str(), "wb");
    if (!f) return false;
    std::fclose(f);
    fs::remove(probe, ec);
    return true;
}

}  // namespace

std::string externalStorageDir() {
    const char* e = std::getenv("EXTERNAL_STORAGE");
    std::string s = e && *e ? e : "/storage/emulated/0";
    if (s.back() != '/') s += '/';
    return s + ".PulseforgeRewrite/";
}

int storageChoice() {
    std::string had;
    if (FILE* f = std::fopen((appDir() + "storage-type.txt").c_str(), "rb")) {
        char b[32];
        had.assign(b, std::fread(b, 1, sizeof b, f));
        std::fclose(f);
    }
    return had.rfind("external", 0) == 0 ? 1 : 0;
}

bool setStorageChoice(int type) {
    FILE* f = std::fopen((appDir() + "storage-type.txt").c_str(), "wb");
    if (!f) return false;
    std::fputs(type == 1 ? "external\n" : "data\n", f);
    std::fclose(f);
    return true;
}

int storageType() { return gStorageInUse; }
bool storageAccess() { return callBool("hasAllFilesAccess"); }
void askStorageAccess() { callBool("askAllFilesAccess"); }

bool micAllowed(bool ask) {
    Jni j;
    if (!j.env) return false;
    jclass cls = activityClass(j.env);
    if (!cls) return false;
    bool r = false;
    if (jmethodID m = j.env->GetMethodID(cls, "micAllowed", "(Z)Z")) {
        r = j.env->CallBooleanMethod(GetAndroidApp()->activity->clazz, m, jboolean(ask ? JNI_TRUE : JNI_FALSE)) == JNI_TRUE;
        std::string err;
        if (j.failed(err, "micAllowed")) r = false;
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    return r;
}

void lanListen(bool on) {
    Jni j;
    if (!j.env) return;
    jclass cls = activityClass(j.env);
    if (!cls) return;
    if (jmethodID m = j.env->GetMethodID(cls, "lanListen", "(Z)V")) {
        j.env->CallVoidMethod(GetAndroidApp()->activity->clazz, m, jboolean(on ? JNI_TRUE : JNI_FALSE));
        std::string err;
        j.failed(err, "lanListen");
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
}

std::string dataDir() {
    std::string s = appDir();
    gStorageInUse = 0;
    // Options > Storage type: External, .PulseforgeRewrite in the phone's
    // own storage (issue #104), once the game may write there.
    if (storageChoice() == 1) {
        const std::string ext = externalStorageDir();
        if (writable(ext)) {
            // The first time, the settings and saves come along (the mods,
            // songs and the rest stay where they were: copy them over in a
            // file manager when wanted).
            std::error_code ec;
            if (!fs::exists(ext + "settings.cfg", ec) && fs::exists(s + "settings.cfg", ec)) {
                fs::copy_file(s + "settings.cfg", ext + "settings.cfg", fs::copy_options::skip_existing, ec);
                for (const char* d : {"saves", "replays"})
                    if (fs::is_directory(s + d, ec))
                        fs::copy(s + d, ext + d, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
            }
            s = ext;
            gStorageInUse = 1;
        } else {
            logInfo("storage: External chosen but " + ext + " cannot be written (All files access?): Data used");
        }
    }
    setStaticString("gameBase", s);  // where the Java side copies what it imports
    logInfo("data folder: " + s);
    return s;
}

std::string userDir() { return dataDir(); }

void prepareDataDir(const std::string& base) {
    std::error_code ec;
    for (const char* d : {"mods", "songs", "replays", "saves", "cache"}) fs::create_directories(base + d, ec);
    android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->assetManager) return;
    // Once a version, every file again: a table corrected in place can keep
    // its size, and the size is all the check between versions looks at.
    const std::string stamp = base + "assets/copied-version.txt";
    std::string had;
    if (FILE* f = std::fopen(stamp.c_str(), "rb")) {
        char b[64];
        had.assign(b, std::fread(b, 1, sizeof b, f));
        std::fclose(f);
    }
    const bool fresh = had != GH_VERSION;
    AAssetManager* mgr = app->activity->assetManager;
    // The game's own files are copied again; songs/ is the player's too, so a
    // file there is replaced only when it differs in size (as before).
    bool copied = copyAssetDir(mgr, "assets/fonts", base + "assets/fonts/", fresh);
    copied = copyAssetDir(mgr, "assets/lang", base + "assets/lang/", fresh) && copied;  // the other languages' tables
    copied = copyAssetDir(mgr, "assets/credits", base + "assets/credits/", fresh) && copied;  // the people's pictures (issue #80)
    copied = copyAssetDir(mgr, "assets/images/noteSkins", base + "assets/images/noteSkins/", fresh) && copied;  // the game's own note skins (#104)
    copied = copyAssetDir(mgr, "songs", base + "songs/", false) && copied;
    // The version is noted only once every file is in: what failed (a full
    // storage) is copied again at the next start.
    if (fresh && copied)
        if (FILE* f = std::fopen(stamp.c_str(), "wb")) {
            std::fputs(GH_VERSION, f);
            std::fclose(f);
        }
}

void setVsync(bool on) {
    const EGLDisplay d = eglGetCurrentDisplay();
    if (d != EGL_NO_DISPLAY) eglSwapInterval(d, on ? 1 : 0);
}

void gpuFinish() { glFinish(); }

std::vector<std::string> launchArgs() {
    std::vector<std::string> out;
    const std::string s = staticString("launchArgs");
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t e = i;
        while (e < s.size() && s[e] != ' ') ++e;
        if (e > i) out.push_back(s.substr(i, e - i));
        i = e;
    }
    return out;
}

std::string publishVideo(const std::string& path, const std::string& name) {
    Jni j;
    if (!j.env) return {};
    jclass cls = activityClass(j.env);
    if (!cls) return {};
    std::string out;
    if (jmethodID m = j.env->GetMethodID(cls, "publishVideo", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;")) {
        jstring jp = j.env->NewStringUTF(path.c_str()), jn = j.env->NewStringUTF(name.c_str());
        auto r = static_cast<jstring>(j.env->CallObjectMethod(GetAndroidApp()->activity->clazz, m, jp, jn));
        std::string err;
        if (!j.failed(err, "publishing the video") && r) {
            const char* u = j.env->GetStringUTFChars(r, nullptr);
            if (u) out = u;
            j.env->ReleaseStringUTFChars(r, u);
        }
        if (r) j.env->DeleteLocalRef(r);
        j.env->DeleteLocalRef(jp);
        j.env->DeleteLocalRef(jn);
    }
    j.env->ExceptionClear();
    j.env->DeleteLocalRef(cls);
    if (!out.empty()) logInfo("video in " + out);
    return out;
}

void afterWindowInit() {
    g_background = false;
    g_resumed = false;
    g_touches.clear();
    SetLoadFileDataCallback(loadFileData);
    SetLoadFileTextCallback(loadFileText);
    SetSaveFileDataCallback(saveFileData);
    SetSaveFileTextCallback(saveFileText);
    android_app* app = GetAndroidApp();
    if (!app) return;
    keepAwake(true);  // until Options > Keep the screen on says otherwise (issue #199)
    if (app->onAppCmd != onAppCmd) {
        g_raylibCmd = app->onAppCmd;
        app->onAppCmd = onAppCmd;
    }
    if (app->onInputEvent != onInputEvent) {
        g_raylibInput = app->onInputEvent;
        app->onInputEvent = onInputEvent;
    }
}

// Options > Keep the screen on (issue #199): the window's flag, changed only
// when it changes.
void keepAwake(bool on) {
    static int was = -1;
    if (int(on) == was) return;
    android_app* app = GetAndroidApp();
    if (!app || !app->activity) return;
    was = int(on);
    if (on) ANativeActivity_setWindowFlags(app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
    else ANativeActivity_setWindowFlags(app->activity, 0, AWINDOW_FLAG_KEEP_SCREEN_ON);
}

bool inBackground() { return g_background.load(); }
bool takeResumed() { return g_resumed.exchange(false); }
void rememberVolume(float v) { g_volume = v; }

std::string displayPath(const std::string& path) {
    for (const char* prefix : {"/storage/emulated/0/", "/sdcard/"})
        if (path.rfind(prefix, 0) == 0) return path.substr(std::string(prefix).size());
    return path;
}

// CANCEL during a download (issue #208): its connection cut at once from
// another thread, instead of the stop waiting for the read going on to end
// (up to its 15 s timeout when the network is gone). HttpURLConnection's
// disconnect() may be called from any thread; the read then throws.
struct Cutter {
    std::thread th;
    std::atomic<bool> over{false};
    JavaVM* vm = nullptr;
    jobject conn = nullptr;  // a global reference while watched
    jmethodID disconnect = nullptr;
    void watch(JNIEnv* env, jobject c, jclass cls, Transfer* t) {
        if (!t || th.joinable()) return;
        disconnect = env->GetMethodID(cls, "disconnect", "()V");
        if (env->ExceptionCheck() || !disconnect || env->GetJavaVM(&vm) != JNI_OK || !vm) {
            env->ExceptionClear();
            return;
        }
        conn = env->NewGlobalRef(c);
        if (!conn) return;
        th = std::thread([this, t] {
            while (!over.load()) {
                if (t->stop.load()) {
                    JNIEnv* e = nullptr;
                    if (vm->AttachCurrentThread(&e, nullptr) == JNI_OK && e) {
                        e->CallVoidMethod(conn, disconnect);
                        e->ExceptionClear();
                        vm->DetachCurrentThread();
                    }
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
    }
    void finish(JNIEnv* env) {
        over = true;
        if (th.joinable()) th.join();
        if (conn) env->DeleteGlobalRef(conn);
        conn = nullptr;
    }
};

bool download(const std::string& url, const std::string& dest, std::string& err, const std::string& range, Transfer* t,
              uint64_t resumeFrom) {
    if (t && t->stop.load()) {
        err = "cancelled";
        return false;
    }
    Jni j;
    JNIEnv* env = j.env;
    if (!env) { err = "no Java environment"; return false; }
    env->PushLocalFrame(64);
    bool ok = false;
    FILE* f = nullptr;
    jobject conn = nullptr, in = nullptr;
    jclass connCls = nullptr, inCls = nullptr;
    Cutter cutter;
    do {
        jclass urlCls = env->FindClass("java/net/URL");
        jmethodID ctor = urlCls ? env->GetMethodID(urlCls, "<init>", "(Ljava/lang/String;)V") : nullptr;
        if (!ctor || j.failed(err, "java.net.URL")) break;
        jobject u = env->NewObject(urlCls, ctor, env->NewStringUTF(url.c_str()));
        if (j.failed(err, "bad URL")) break;
        conn = env->CallObjectMethod(u, env->GetMethodID(urlCls, "openConnection", "()Ljava/net/URLConnection;"));
        if (j.failed(err, "cannot connect") || !conn) break;
        connCls = env->FindClass("java/net/HttpURLConnection");
        if (!connCls || j.failed(err, "HttpURLConnection")) break;
        cutter.watch(env, conn, connCls, t);
        env->CallVoidMethod(conn, env->GetMethodID(connCls, "setConnectTimeout", "(I)V"), 15000);
        // A stalled read (the Wi-Fi gone) gives up after 15 s, and a cancel
        // waits for a read to end; the caller tries again (issue #205).
        env->CallVoidMethod(conn, env->GetMethodID(connCls, "setReadTimeout", "(I)V"), 15000);
        env->CallVoidMethod(conn, env->GetMethodID(connCls, "setInstanceFollowRedirects", "(Z)V"), JNI_TRUE);
        env->CallVoidMethod(conn, env->GetMethodID(connCls, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V"),
                            env->NewStringUTF("User-Agent"), env->NewStringUTF("GodsHand"));
        const std::string want = !range.empty() ? range : resumeFrom ? std::to_string(resumeFrom) + "-" : std::string();
        if (!want.empty())
            env->CallVoidMethod(conn, env->GetMethodID(connCls, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V"),
                                env->NewStringUTF("Range"), env->NewStringUTF(("bytes=" + want).c_str()));
        if (j.failed(err, "request setup")) break;
        const jint code = env->CallIntMethod(conn, env->GetMethodID(connCls, "getResponseCode", "()I"));
        if (j.failed(err, "no response")) break;
        if (resumeFrom && range.empty() && code == 416) {  // nothing past what it has: the whole file is there
            ok = true;
            break;
        }
        if (code < 200 || code >= 300) {
            err = "HTTP " + std::to_string(code);
            break;
        }
        if (!range.empty() && code != 206 && t && t->keep.load()) {  // the whole file, not the part asked for
            err = "no ranges";
            break;
        }
        // Going on from resumeFrom only when the server sent that part (206).
        const bool append = resumeFrom && range.empty() && code == 206;
        uint64_t got = append ? resumeFrom : 0;
        if (t) {
            t->done = got;
            jstring lenS = (jstring)env->CallObjectMethod(conn, env->GetMethodID(connCls, "getHeaderField", "(Ljava/lang/String;)Ljava/lang/String;"),
                                                          env->NewStringUTF("Content-Length"));
            env->ExceptionClear();
            if (lenS) {
                const char* c = env->GetStringUTFChars(lenS, nullptr);
                const uint64_t len = c ? std::strtoull(c, nullptr, 10) : 0;
                if (c) env->ReleaseStringUTFChars(lenS, c);
                if (len && !t->total.load()) t->total = got + len;
            }
        }
        in = env->CallObjectMethod(conn, env->GetMethodID(connCls, "getInputStream", "()Ljava/io/InputStream;"));
        if (j.failed(err, "cannot read") || !in) break;
        inCls = env->FindClass("java/io/InputStream");
        jmethodID readM = env->GetMethodID(inCls, "read", "([B)I");
        jbyteArray buf = env->NewByteArray(1 << 16);
        f = std::fopen(dest.c_str(), append ? "ab" : "wb");
        if (!f) { err = "cannot write " + dest; break; }
        std::vector<jbyte> tmp(1 << 16);
        bool readOk = true;
        for (;;) {
            if (t && t->stop.load()) { err = "cancelled"; readOk = false; break; }
            const jint n = env->CallIntMethod(in, readM, buf);
            if (j.failed(err, "download interrupted")) { readOk = false; break; }
            if (n < 0) break;
            if (n == 0) continue;
            env->GetByteArrayRegion(buf, 0, n, tmp.data());
            if (std::fwrite(tmp.data(), 1, size_t(n), f) != size_t(n)) { err = "disk full?"; readOk = false; break; }
            got += uint64_t(n);
            if (t) t->done = got;
        }
        ok = readOk;
    } while (false);
    cutter.finish(env);
    if (!ok && t && t->stop.load()) err = "cancelled";  // whatever the cut connection threw
    if (f && std::fclose(f) != 0) ok = false;
    if (in && inCls) {
        env->CallVoidMethod(in, env->GetMethodID(inCls, "close", "()V"));
        env->ExceptionClear();
    }
    if (conn && connCls) {
        env->CallVoidMethod(conn, env->GetMethodID(connCls, "disconnect", "()V"));
        env->ExceptionClear();
    }
    env->PopLocalFrame(nullptr);
    if (!ok) {
        // What came stays when it goes on from there next time (resumeFrom);
        // a download of the whole file or of a range leaves nothing.
        // A piece of getParallel's keeps what came (t->keep), unless it was the wrong part.
        std::error_code ec;
        const bool keep = t && t->keep.load() && err != "no ranges";
        if ((!resumeFrom || !range.empty()) && !keep) fs::remove(dest, ec);
        logInfo("download failed: " + url + " (" + err + ")");
    }
    return ok;
}

#elif defined(GH_IOS)

// iPhone and iPad: platform_ios.mm (UIKit, Foundation).

#else  // desktop

bool touchFirst() { return false; }
bool touchEvents() { return false; }
void takeTouchEvents(std::vector<TouchEvent>&) {}
void log(const std::string&) {}
std::string dataDir() { return ""; }
std::string userDir() {
#if defined(_WIN32)
    const wchar_t* app = _wgetenv(L"APPDATA");
    if (!app || !*app) return "";
    const std::u8string u = (fs::path(app) / L"GodsHand").u8string();
    return std::string(u.begin(), u.end()) + "/";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return home && *home ? std::string(home) + "/Library/Application Support/GodsHand/" : std::string();
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg == '/') return std::string(xdg) + "/GodsHand/";
    const char* home = std::getenv("HOME");
    return home && *home ? std::string(home) + "/.local/share/GodsHand/" : std::string();
#endif
}
void prepareDataDir(const std::string&) {}
void afterWindowInit() {}
void setVsync(bool on) {
    if (on) SetWindowState(FLAG_VSYNC_HINT);
    else ClearWindowState(FLAG_VSYNC_HINT);
}

void gpuFinish() { glFinish(); }
std::vector<std::string> launchArgs() { return {}; }
std::string publishVideo(const std::string&, const std::string&) { return {}; }
bool inBackground() { return false; }
bool takeResumed() { return false; }
void rememberVolume(float) {}
std::string displayPath(const std::string& path) { return path; }
bool download(const std::string&, const std::string&, std::string& err, const std::string&, Transfer*, uint64_t) {
    err = "not available on this platform";
    return false;
}
bool pickModZips() { return false; }
bool openUrl(const std::string& url) {
    if (url.rfind("https://", 0) != 0) return false;
    OpenURL(url.c_str());
    return true;
}
std::string pickFolder(const std::string& title) { return pickFolderNative(title); }
std::vector<std::string> pickFiles(const std::string& title, const std::string& pattern) { return pickFilesNative(title, pattern); }
std::vector<std::string> pickedFiles() { return {}; }
Import importStatus(int* count) {
    if (count) *count = 0;
    return Import::Idle;
}
void resetImport() {}
// askText, textStatus and resetText: system_ui.cpp (issue #193).

#endif

#if !defined(__ANDROID__)
// Storage type: Android's alone.
std::string externalStorageDir() { return ""; }
int storageChoice() { return 0; }
bool setStorageChoice(int) { return false; }
int storageType() { return 0; }
bool storageAccess() { return false; }
void askStorageAccess() {}
bool micAllowed(bool) { return true; }  // iOS asks by itself the first time (NSMicrophoneUsageDescription)
void lanListen(bool) {}
#endif

}  // namespace gh::platform
