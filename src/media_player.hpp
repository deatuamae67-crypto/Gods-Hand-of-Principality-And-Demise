// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The media player (issue #114: "Implement metrolist to the engine, so that
// people can listen to their fav song or see their fav videos while doing
// whatever they're doing on the engine. Also could be useful to easily
// download the pretended songs / videos for charts"): the player's own songs
// and videos from the media folder, over every screen - CTRL+M shows its
// panel, Options > Media player too - and files fetched from a direct link
// into that folder. Metrolist itself plays YouTube Music, which a game cannot
// take in: YouTube's terms keep its music and videos to its own apps, and
// nothing lets a program fetch them otherwise.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "editor_ui.hpp"
#include "input.hpp"
#include "media_files.hpp"
#include "raylib.h"
#include "video.hpp"

namespace gh {

class MediaPlayer {
public:
    MediaPlayer() = default;
    ~MediaPlayer();
    MediaPlayer(const MediaPlayer&) = delete;
    MediaPlayer& operator=(const MediaPlayer&) = delete;

    // The folder its songs and videos are kept in (made when missing), and
    // the game's own (curl and ffmpeg beside the game, cache/).
    void setup(const std::string& folder, const std::string& gameDir);
    void shutdown();  // before the sound device closes
    // Each frame, before the screen's: CTRL+M, the sound going on, a
    // conversion or a download. True: the panel takes this frame's input.
    bool update(Input& in, double dt);
    // On the canvas, over the screen: the panel, or a video's picture in the
    // corner and the name of a track that starts while it is hidden.
    void draw();
    void show(bool on);
    bool shown() const { return shown_; }
    bool playing() const { return (musicOn_ || videoOn_) && !paused_; }
    const std::string& folder() const { return folder_; }
    const std::vector<std::string>& files() const { return files_; }

private:
    struct Download;
    void rescan();
    void play(int index);
    void openNow(const std::string& path, bool video);
    void stopNow();
    void failed(const std::string& why);
    void next(bool byItself);
    void previous();
    void togglePause();
    void applyVolume();
    double position() const;
    double length() const;
    void seek(double seconds);
    void startDownload();
    // The status line: an English text, translated (asIs: already in the language).
    void say(const std::string& s, bool asIs = false);
    void panel();
    Rectangle cornerRect() const;

    std::string folder_, gameDir_;
    std::vector<std::string> files_;
    int cur_ = -1;  // in files_
    std::string curName_;
    bool shown_ = false, paused_ = false;
    // A song through raylib's music stream (read into memory first: any
    // file name opens), or a video with its sound.
    Music music_{};
    bool musicOn_ = false;
    std::vector<unsigned char> data_;
    VideoPlayer video_;
    bool videoOn_ = false;
    // A file waiting for ffmpeg's copy.
    std::string converting_;
    bool convertingVideo_ = false;
    double convertPoll_ = 0;
    bool skip_ = false;           // a track would not play: on to the next, next frame
    int failures_ = 0;            // tracks in a row that would not play
    std::vector<int> history_;    // the tracks played before (Previous, shuffled)
    unsigned rng_ = 0x9E3779B9u;  // shuffle
    Input in_;                    // this frame's input, for the panel drawn later
    edui::Ui ui_;
    float listScroll_ = 0;
    std::string link_;
    std::shared_ptr<Download> download_;
    double downloadPoll_ = 0;
    unsigned long long downloadBytes_ = 0;
    std::string status_;
    double statusAt_ = -100, toastAt_ = -100;
};

}  // namespace gh
