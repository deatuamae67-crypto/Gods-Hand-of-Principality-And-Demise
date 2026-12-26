// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "media_player.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>

#include "app.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "net.hpp"
#include "platform.hpp"
#include "process.hpp"
#include "system_media.hpp"

namespace gh {

namespace {

namespace fs = std::filesystem;
using gfx::Align;
using gfx::FontId;

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}
std::string fileName(const std::string& p) { return pathStr(toPath(p).filename()); }

bool readAll(const std::string& path, std::vector<unsigned char>& out) {
    std::ifstream f(toPath(path), std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    if (n <= 0 || n > (std::streamoff(1) << 31) - 1) return false;
    out.resize(size_t(n));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(out.data()), n);
    return bool(f);
}

std::string megabytes(unsigned long long b) {
    char s[32];
    std::snprintf(s, sizeof s, "%.1f MB", double(b) / (1024.0 * 1024.0));
    return s;
}

// Text that is the player's (names, links): as it is, not translated.
void plain(const std::string& s, float x, float y, float size, Color c, Align a = Align::Left) {
    const i18n::Untranslated asIs;
    gfx::text(FontId::Ui, s, x, y, size, c, a);
}
// A line cut to `w` pixels, "..." at its end (the text as it is: already
// translated, or a name).
std::string fit(const std::string& s, float size, float w) {
    const i18n::Untranslated asIs;
    if (gfx::measure(FontId::Ui, s, size).x <= w) return s;
    std::string t = s;
    while (!t.empty() && gfx::measure(FontId::Ui, t + "...", size).x > w) {
        t.pop_back();
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
        if (!t.empty() && static_cast<unsigned char>(t.back()) >= 0xC0) t.pop_back();
    }
    return t + "...";
}

bool youTubeLink(const std::string& url) {
    const std::string u = toLower(url);
    for (const char* h : {"youtube.com", "youtu.be", "youtube-nocookie.com", "music.youtube"})
        if (u.find(h) != std::string::npos) return true;
    return false;
}

constexpr Rectangle kBox{200, 56, 880, 608};
constexpr float kRow = 26;

}  // namespace

struct MediaPlayer::Download {
    std::string url, folder, gameDir, tmp;  // tmp: where it is written (+ ".part" while it comes)
    std::atomic<bool> done{false};
    std::string error, savedAs;  // set before done
};

MediaPlayer::~MediaPlayer() { shutdown(); }

void MediaPlayer::setup(const std::string& folder, const std::string& gameDir) {
    folder_ = folder;
    gameDir_ = gameDir;
    std::error_code ec;
    if (!folder_.empty()) fs::create_directories(toPath(folder_), ec);
    rng_ ^= unsigned(nowSec() * 1000003.0);
    rescan();
}

void MediaPlayer::shutdown() { stopNow(); }

void MediaPlayer::rescan() {
    const std::string was = cur_ >= 0 && cur_ < int(files_.size()) ? files_[size_t(cur_)] : std::string();
    files_ = folder_.empty() ? std::vector<std::string>() : listMedia(folder_);
    cur_ = -1;
    for (size_t i = 0; i < files_.size(); ++i)
        if (files_[i] == was) cur_ = int(i);
    history_.clear();
}

void MediaPlayer::stopNow() {
    if (musicOn_) {
        StopMusicStream(music_);
        UnloadMusicStream(music_);
        music_ = Music{};
        musicOn_ = false;
    }
    data_.clear();
    data_.shrink_to_fit();
    if (videoOn_) {
        video_.close();
        videoOn_ = false;
    }
    converting_.clear();
    paused_ = false;
}

void MediaPlayer::say(const std::string& s, bool asIs) {
    status_ = asIs ? s : i18n::trText(s);
    statusAt_ = app().now;
}

void MediaPlayer::failed(const std::string& why) {
    say(why);
    stopNow();
    // On to the next one, next frame (not from here: a folder of files that
    // will not play must not go round in one frame).
    if (++failures_ < int(files_.size())) skip_ = true;
    else failures_ = 0;
}

void MediaPlayer::play(int index) {
    if (index < 0 || index >= int(files_.size())) return;
    stopNow();
    cur_ = index;
    const std::string& path = files_[size_t(index)];
    curName_ = fileName(path);
    const MediaKind k = mediaKindOf(path);
    // Issue #219: the system's decoders play a video as it is (Android, Windows).
    if (k == MediaKind::VideoConvert && sysmedia::available() && video_.open(path, false, true)) {
        videoOn_ = true;
        failures_ = 0;
        paused_ = false;
        applyVolume();
        toastAt_ = app().now;
        return;
    }
    if (k == MediaKind::AudioConvert || k == MediaKind::VideoConvert) {
        converting_ = path;  // update() asks for ffmpeg's copy until it is there
        convertingVideo_ = isVideo(k);
        convertPoll_ = 0;
        return;
    }
    openNow(path, isVideo(k));
}

void MediaPlayer::openNow(const std::string& path, bool video) {
    if (video) {
        videoOn_ = video_.open(path, false, true);
        if (!videoOn_) {
            failed("Could not play: " + curName_);
            return;
        }
    } else {
        std::string ext = toLower(pathStr(toPath(path).extension()));
        if (!readAll(path, data_)) {
            failed("Could not read: " + curName_);
            return;
        }
        music_ = LoadMusicStreamFromMemory(ext.c_str(), data_.data(), int(data_.size()));
        if (!IsMusicValid(music_)) {
            data_.clear();
            failed("Could not play: " + curName_);
            return;
        }
        music_.looping = false;
        PlayMusicStream(music_);
        musicOn_ = true;
    }
    failures_ = 0;
    paused_ = false;
    applyVolume();
    toastAt_ = app().now;
}

void MediaPlayer::applyVolume() {
    const float v = float(clampv(app().settings.mediaVolume, 0, 100)) / 100.0f;
    if (musicOn_) SetMusicVolume(music_, v);
    if (videoOn_) video_.setVolume(v);
}

double MediaPlayer::position() const {
    if (musicOn_) return GetMusicTimePlayed(music_);
    if (videoOn_) return video_.time();
    return 0;
}
double MediaPlayer::length() const {
    if (musicOn_) return GetMusicTimeLength(music_);
    if (videoOn_) return video_.duration();
    return 0;
}
void MediaPlayer::seek(double s) {
    s = std::max(0.0, std::min(s, std::max(0.0, length() - 0.05)));
    if (musicOn_) SeekMusicStream(music_, float(s));
    if (videoOn_) video_.seek(s);
}

void MediaPlayer::next(bool byItself) {
    if (files_.empty()) {
        stopNow();
        return;
    }
    const Settings& st = app().settings;
    if (byItself && st.mediaRepeat == 2 && cur_ >= 0 && cur_ < int(files_.size())) {  // the track again
        play(cur_);
        return;
    }
    int n = cur_ + 1;
    if (st.mediaShuffle && files_.size() > 1) {
        do {
            rng_ = rng_ * 1664525u + 1013904223u;
            n = int((rng_ >> 8) % unsigned(files_.size()));
        } while (n == cur_);
    } else if (n >= int(files_.size())) {
        if (byItself && st.mediaRepeat == 0) {  // the end of the list
            stopNow();
            return;
        }
        n = 0;
    }
    if (cur_ >= 0) history_.push_back(cur_);
    if (history_.size() > 256) history_.erase(history_.begin());
    play(n);
}

void MediaPlayer::previous() {
    if (position() > 3.0) {  // back to its start first
        seek(0);
        return;
    }
    if (!history_.empty()) {
        const int p = history_.back();
        history_.pop_back();
        if (p < int(files_.size())) {
            play(p);
            return;
        }
    }
    if (!files_.empty()) play(cur_ <= 0 ? int(files_.size()) - 1 : cur_ - 1);
}

void MediaPlayer::togglePause() {
    if (!musicOn_ && !videoOn_) {
        if (!converting_.empty()) return;
        if (cur_ >= 0 && cur_ < int(files_.size())) play(cur_);
        else if (!files_.empty()) play(app().settings.mediaShuffle ? int(rng_ % unsigned(files_.size())) : 0);
        else say("No songs or videos yet: put them in the media folder, or download one by its link");
        return;
    }
    paused_ = !paused_;
    if (musicOn_) {
        if (paused_) PauseMusicStream(music_);
        else ResumeMusicStream(music_);
    }
    if (videoOn_) video_.pause(paused_);
}

void MediaPlayer::show(bool on) {
    shown_ = on;
    in_.swallow();  // what closed it last time (ESC, a click outside) is not pressed again
    ui_.focus.clear();
    ui_.dropId.clear();
    if (on) rescan();  // files copied in meanwhile
}

void MediaPlayer::startDownload() {
    const std::string url = trim(link_);
    if (youTubeLink(url)) {
        say("YouTube links cannot be downloaded: its music and videos play only in its own apps. A direct link to a file works.");
        return;
    }
    if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) {
        say("A link starts with https://");
        return;
    }
    if (download_) {
        say("A download is on its way already");
        return;
    }
    if (folder_.empty()) return;
    auto d = std::make_shared<Download>();
    d->url = url;
    d->folder = folder_;
    d->gameDir = gameDir_;
    d->tmp = pathStr(toPath(folder_) / ".download");  // no media ending: not listed meanwhile
    download_ = d;
    downloadBytes_ = 0;
    say("Downloading...");
    std::thread([d] {
        net::Http http(d->gameDir);
        std::string err;
        if (!http.available()) {
            d->error = "No way to download here (curl was not found)";
        } else if (!http.get(d->url, d->tmp, err)) {
            d->error = err.empty() ? std::string("The download failed") : "The download failed: " + err;
        } else {
            unsigned char head[64] = {};
            size_t got = 0;
            if (std::ifstream f{toPath(d->tmp), std::ios::binary}) {
                f.read(reinterpret_cast<char*>(head), sizeof head);
                got = size_t(f.gcount());
            }
            const std::string sniffed = mediaExtFromBytes(head, got);
            std::string name = mediaNameFromUrl(d->url);
            size_t lead = 0;  // a page (a sign-in, an error) where the file should be
            while (lead < got && (head[lead] == ' ' || head[lead] == '\t' || head[lead] == '\r' || head[lead] == '\n' ||
                                  head[lead] == 0xEF || head[lead] == 0xBB || head[lead] == 0xBF))
                ++lead;
            if (sniffed.empty() && (got == 0 || (lead < got && (head[lead] == '<' || head[lead] == '{')))) {
                d->error = "That link is not a song or a video (a page, or a file the player does not know)";
            } else if (mediaKindOf(name) == MediaKind::None) {
                if (sniffed.empty()) d->error = "That link is not a song or a video (a page, or a file the player does not know)";
                else name = (name.empty() ? std::string("download") : name) + sniffed;
            }
            if (d->error.empty()) {
                const std::string dest = freeMediaPath(d->folder, name);
                std::error_code ec;
                fs::rename(toPath(d->tmp), toPath(dest), ec);
                if (ec) d->error = "Could not keep it in the media folder";
                else d->savedAs = dest;
            }
        }
        if (!d->error.empty()) {
            std::error_code ec;
            fs::remove(toPath(d->tmp), ec);
        }
        d->done = true;
    }).detach();
}

bool MediaPlayer::update(Input& in, double dt) {
    App& a = app();
    // The sound going on.
    if (musicOn_) {
        UpdateMusicStream(music_);
        if (!paused_ && IsAudioDeviceReady() && !IsMusicStreamPlaying(music_)) next(true);
    }
    if (videoOn_ && !paused_) {
        video_.update(dt);
        if (video_.ended()) next(true);
    }
    if (skip_) {
        skip_ = false;
        next(true);
    }
    if (!converting_.empty() && a.now >= convertPoll_) {
        convertPoll_ = a.now + 0.25;
        const VideoSource s = playableMedia(converting_, convertingVideo_, gameDir_);
        if (!s.error.empty()) {
            failed(s.error.find("needs ffmpeg") != std::string::npos
                       ? "Needs ffmpeg to play (install it, or put ffmpeg next to the game): " + curName_
                       : "Could not convert with ffmpeg: " + curName_);
        } else if (!s.converting) {
            const bool v = convertingVideo_;
            converting_.clear();
            openNow(s.playable, v);
        }
    }
    if (download_) {
        if (download_->done) {
            if (!download_->error.empty()) {
                say(download_->error);
            } else {
                say("Saved: " + fileName(download_->savedAs));
                link_.clear();
                rescan();
            }
            download_.reset();
        } else if (a.now >= downloadPoll_) {
            downloadPoll_ = a.now + 0.25;
            std::error_code ec;
            const auto n = fs::file_size(toPath(download_->tmp + ".part"), ec);
            if (!ec) downloadBytes_ = n;
        }
    }

    // CTRL+M anywhere; a click on the video in the corner.
    const bool ctrl = in.isDown(KEY_LEFT_CONTROL) || in.isDown(KEY_RIGHT_CONTROL);
    if (ctrl && in.pressed(KEY_M)) {
        show(!shown_);
        return true;
    }
    if (!shown_) {
        if (videoOn_ && a.settings.mediaCorner && in.mousePressed(MOUSE_BUTTON_LEFT) &&
            CheckCollisionPointRec(gfx::toCanvas(GetMousePosition()), cornerRect())) {
            show(true);
            return true;
        }
        return false;
    }
    in_ = in;  // the panel's, drawn after the screen
    return true;
}

Rectangle MediaPlayer::cornerRect() const {
    float w = 320, h = 180;
    if (videoOn_ && video_.width() > 0 && video_.height() > 0) {
        const float r = float(video_.width()) / float(video_.height());
        if (r >= 16.0f / 9.0f) h = w / r;
        else w = h * r;
    }
    return {gfx::W - 16 - w, gfx::H - 16 - h, w, h};
}

void MediaPlayer::draw() {
    App& a = app();
    if (shown_) {
        panel();
        return;
    }
    if (videoOn_ && a.settings.mediaCorner) {
        const Rectangle r = cornerRect();
        DrawRectangleRec({r.x - 3, r.y - 3, r.width + 6, r.height + 6}, Color{0, 0, 0, 200});
        const Texture2D& t = video_.texture();
        if (t.id) DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, r, {0, 0}, 0, WHITE);
        if (paused_) gfx::text(FontId::Ui, "Paused", r.x + r.width * 0.5f, r.y + r.height * 0.5f - 12, 22, WHITE, Align::Center, 1.5f);
    }
    // A track that starts while the panel is hidden: its name, a moment.
    const double since = a.now - toastAt_;
    if ((musicOn_ || videoOn_) && since < 3.0) {
        const float al = float(std::min(1.0, 3.0 - since));
        const std::string line = fit(curName_, 20, 520);
        const float lw = gfx::measure(FontId::Ui, line, 20).x + gfx::measure(FontId::Ui, i18n::tr("Playing"), 16).x;
        DrawRectangleRec({12, gfx::H - 52, lw + 36, 40}, gfx::fade(BLACK, 0.7f * al));
        gfx::text(FontId::Ui, "Playing", 24, gfx::H - 42, 16, gfx::fade(edui::kAccent, al));
        plain(line, 30 + gfx::measure(FontId::Ui, i18n::tr("Playing"), 16).x, gfx::H - 44, 20, gfx::fade(WHITE, al));
    }
}

void MediaPlayer::panel() {
    App& a = app();
    Settings& st = a.settings;
    ui_.gameLook = true;  // the game's own boxes, whatever the editors' look
    ui_.in = &in_;
    ui_.mouse = gfx::toCanvas(GetMousePosition());
    ui_.click = in_.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()));
    ui_.rclick = in_.mousePressed(MOUSE_BUTTON_RIGHT);
    ui_.wheel = in_.wheel();
    ui_.used = false;
    const bool typing = !ui_.focus.empty();

    DrawRectangleRec({0, 0, gfx::W, gfx::H}, Color{0, 0, 0, 110});
    DrawRectangleRounded(kBox, 0.03f, 6, edui::kPfPanel);
    DrawRectangleRoundedLinesEx(kBox, 0.03f, 6, 1.5f, Color{110, 92, 150, 200});
    const float x0 = kBox.x + 20, x1 = kBox.x + kBox.width - 20;
    gfx::text(FontId::Ui, "MEDIA PLAYER", x0, kBox.y + 14, 26, edui::kAccent);
    if (ui_.button({x1 - 40, kBox.y + 12, 40, 32}, "X")) {
        show(false);
        return;
    }

    // Now playing, where it is, the bar to jump in it.
    std::string now = curName_;
    if (!converting_.empty()) now += "   (" + std::string(i18n::tr("converting with ffmpeg...")) + ")";
    if (now.empty() || (!musicOn_ && !videoOn_ && converting_.empty())) {
        gfx::text(FontId::Ui, files_.empty() ? "No songs or videos yet" : "Nothing playing", x0, kBox.y + 56, 20, edui::kPfDim);
    } else {
        plain(fit(now, 20, x1 - x0), x0, kBox.y + 56, 20, edui::kPfInk);
    }
    const Rectangle bar{x0, kBox.y + 88, x1 - x0, 12};
    const double len = length(), pos = position();
    DrawRectangleRounded(bar, 0.5f, 4, Color{36, 28, 56, 255});
    if (len > 0) DrawRectangleRounded({bar.x, bar.y, float(bar.width * std::min(1.0, pos / len)), bar.height}, 0.5f, 4, edui::kAccent);
    if (ui_.click && len > 0 && CheckCollisionPointRec(ui_.mouse, {bar.x, bar.y - 6, bar.width, bar.height + 12})) {
        seek(len * double((ui_.mouse.x - bar.x) / bar.width));
        ui_.used = true;
    }
    plain(mediaClock(pos), x0, kBox.y + 106, 16, edui::kPfDim);
    if (len > 0) plain(mediaClock(len), x1, kBox.y + 106, 16, edui::kPfDim, Align::Right);

    // Controls.
    float y = kBox.y + 134;
    if (ui_.button({x0, y, 112, 34}, "Previous")) previous();
    if (ui_.button({x0 + 118, y, 112, 34}, playing() ? "Pause" : "Play")) togglePause();
    if (ui_.button({x0 + 236, y, 112, 34}, "Next")) next(false);
    if (ui_.button({x0 + 366, y, 120, 34}, "Shuffle", st.mediaShuffle)) {
        st.mediaShuffle = !st.mediaShuffle;
        a.saveSettings();
    }
    static const char* const kRepeat[] = {"Repeat: Off", "Repeat: List", "Repeat: Track"};
    if (ui_.button({x0 + 492, y, 180, 34}, kRepeat[clampv(st.mediaRepeat, 0, 2)], st.mediaRepeat != 0)) {
        st.mediaRepeat = (clampv(st.mediaRepeat, 0, 2) + 1) % 3;
        a.saveSettings();
    }
    auto volume = [&](int d) {
        st.mediaVolume = clampv(st.mediaVolume + d, 0, 100);
        applyVolume();
        a.saveSettings();
    };
    if (ui_.button({x1 - 150, y, 36, 34}, "-")) volume(-10);
    plain(std::to_string(st.mediaVolume) + "%", x1 - 75, y + 7, 20, edui::kPfInk, Align::Center);
    if (ui_.button({x1 - 36, y, 36, 34}, "+")) volume(10);

    // The list.
    y += 50;
    const Rectangle list{x0, y, 520, 12 * kRow};
    DrawRectangleRec(list, Color{0, 0, 0, 90});
    const float maxScroll = std::max(0.0f, float(files_.size()) * kRow - list.height);
    if (CheckCollisionPointRec(ui_.mouse, list) && ui_.wheel != 0) listScroll_ -= ui_.wheel * kRow * 3;
    listScroll_ = std::clamp(listScroll_, 0.0f, maxScroll);
    ui_.beginClip(list);
    const int first = int(listScroll_ / kRow);
    for (int i = first; i < int(files_.size()) && float(i) * kRow - listScroll_ < list.height; ++i) {
        const Rectangle r{list.x, list.y + float(i) * kRow - listScroll_, list.width, kRow};
        const bool hot = CheckCollisionPointRec(ui_.mouse, r) && CheckCollisionPointRec(ui_.mouse, list);
        if (i == cur_) DrawRectangleRec(r, Color{90, 66, 140, 255});
        else if (hot) DrawRectangleRec(r, Color{58, 44, 88, 255});
        const std::string& f = files_[size_t(i)];
        const std::string shown = fileName(f);
        plain(isVideo(mediaKindOf(f)) ? "[video]" : "", r.x + r.width - 8, r.y + 5, 14, edui::kPfDim, Align::Right);
        plain(fit(shown, 17, r.width - 80), r.x + 8, r.y + 3, 17, i == cur_ ? edui::kAccent : edui::kPfInk);
        if (hot && ui_.click) {
            ui_.used = true;
            if (cur_ >= 0 && i != cur_) history_.push_back(cur_);
            play(i);
        }
    }
    ui_.endClip();
    if (files_.empty())
        gfx::text(FontId::Ui, "Put songs and videos in the media folder", list.x + list.width * 0.5f, list.y + list.height * 0.5f - 10, 18,
                  edui::kPfDim, Align::Center);
    if (maxScroll > 0) {  // where the list is
        const float h = list.height * list.height / (list.height + maxScroll);
        DrawRectangleRec({list.x + list.width + 3, list.y + (list.height - h) * listScroll_ / maxScroll, 4, h}, edui::kPfDim);
    }

    // The picture, and the folder.
    const float rx = x0 + 540, rw = x1 - rx;
    const Rectangle pic{rx, y, rw, rw * 9.0f / 16.0f};
    DrawRectangleRec(pic, BLACK);
    if (videoOn_ && video_.texture().id && video_.width() > 0 && video_.height() > 0) {
        const float s = std::min(pic.width / float(video_.width()), pic.height / float(video_.height()));
        const float w = float(video_.width()) * s, h = float(video_.height()) * s;
        const Texture2D& t = video_.texture();
        DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, {pic.x + (pic.width - w) * 0.5f, pic.y + (pic.height - h) * 0.5f, w, h},
                       {0, 0}, 0, WHITE);
    } else {
        gfx::text(FontId::Ui, musicOn_ ? "A song: no picture" : "Videos show here", pic.x + pic.width * 0.5f, pic.y + pic.height * 0.5f - 10,
                  17, edui::kPfDim, Align::Center);
    }
    float ry = pic.y + pic.height + 10;
    if (ui_.button({rx, ry, rw, 32}, st.mediaCorner ? "Video in the corner: ON" : "Video in the corner: OFF", st.mediaCorner)) {
        st.mediaCorner = !st.mediaCorner;
        a.saveSettings();
    }
    ry += 38;
    if (ui_.button({rx, ry, rw, 32}, "Open the media folder") && !openWithSystem(folder_)) say("The media folder: " + folder_);
    ry += 38;
    if (ui_.button({rx, ry, rw, 32}, "Look again")) {
        rescan();
        say(TextFormat(i18n::trf(files_.size() == 1 ? "%d file" : "%d files"), int(files_.size())), true);
    }

    // A file from a direct link.
    y = list.y + list.height + 14;
    const bool linkTyped = ui_.focus == "media-link";
    ui_.text("media-link", {x0, y, x1 - x0 - 150, 32}, "Link", link_, 76);
    if (ui_.button({x1 - 140, y, 140, 32}, download_ ? "Downloading" : "Download", download_ != nullptr) && !download_) startDownload();
    if (linkTyped && (in_.pressed(KEY_ENTER) || in_.pressed(KEY_KP_ENTER))) startDownload();
    y += 38;
    std::string line;
    if (download_) line = std::string(i18n::tr("Downloading...")) + " " + megabytes(downloadBytes_);
    else if (a.now - statusAt_ < 12.0) line = status_;
    if (!line.empty()) {  // two lines when it is long
        const i18n::Untranslated asIs;
        std::string rest;
        if (gfx::measure(FontId::Ui, line, 16).x > x1 - x0) {
            size_t cut = line.size();
            while ((cut = line.rfind(' ', cut - 1)) != std::string::npos && cut > 0 &&
                   gfx::measure(FontId::Ui, line.substr(0, cut), 16).x > x1 - x0) {
            }
            if (cut != std::string::npos && cut > 0) {
                rest = line.substr(cut + 1);
                line.resize(cut);
            }
        }
        plain(fit(line, 16, x1 - x0), x0, y, 16, edui::kAccent);
        if (!rest.empty()) plain(fit(rest, 16, x1 - x0), x0, y + 18, 16, edui::kAccent);
    } else {
        plain(fit(std::string(i18n::tr("Songs and videos:")) + " " + folder_, 16, x1 - x0), x0, y, 16, edui::kPfDim);
    }
    gfx::text(FontId::Ui,
              "CTRL+M shows and hides the player. YouTube Music cannot play here: its music plays only in YouTube's own apps.",
              x0, kBox.y + kBox.height - 22, 14, edui::kPfDim);

    // Keys, when nothing is typed: SPACE play or pause, LEFT/RIGHT 5 seconds, ESC closes.
    if (!typing && ui_.focus.empty()) {
        if (in_.pressed(KEY_SPACE)) togglePause();
        if (in_.pressed(KEY_LEFT)) seek(position() - 5);
        if (in_.pressed(KEY_RIGHT)) seek(position() + 5);
        if (in_.pressed(KEY_ESCAPE)) show(false);
    }
    if (typing && in_.pressed(KEY_ESCAPE)) ui_.focus.clear();
    // A click outside the panel closes it.
    if (ui_.click && !ui_.used && !CheckCollisionPointRec(ui_.mouse, kBox)) show(false);
}

}  // namespace gh
