// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The media player's files (issue #114): what a file is, the folder's list,
// the names direct links give.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <fstream>
#include <string>

#include "media_files.hpp"

using namespace gh;

extern int g_fail, g_pass;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

std::string sniff(std::initializer_list<int> bytes) {
    unsigned char b[32] = {};
    size_t n = 0;
    for (int v : bytes) b[n++] = (unsigned char)v;
    return mediaExtFromBytes(b, n);
}
// A literal's bytes, zeros included.
template <size_t N>
std::string sniffText(const char (&s)[N]) {
    return mediaExtFromBytes(reinterpret_cast<const unsigned char*>(s), N - 1);
}

}  // namespace

void runMediaTests() {
    CHECK(mediaKindOf("a/b/Song.MP3") == MediaKind::Audio && mediaKindOf("x.ogg") == MediaKind::Audio && mediaKindOf("t.wav") == MediaKind::Audio);
    // FLAC plays as it is from 3.0.1 (raylib's dr_flac); M4A and Opus are still converted with ffmpeg.
    CHECK(mediaKindOf("x.flac") == MediaKind::Audio && mediaKindOf("x.FLAC") == MediaKind::Audio);
    CHECK(mediaKindOf("x.M4A") == MediaKind::AudioConvert && mediaKindOf("x.opus") == MediaKind::AudioConvert);
    CHECK(mediaKindOf("v.mpg") == MediaKind::Video && mediaKindOf("v.MPEG") == MediaKind::Video);
    CHECK(mediaKindOf("v.mp4") == MediaKind::VideoConvert && mediaKindOf("v.webm") == MediaKind::VideoConvert);
    CHECK(mediaKindOf("notes.txt") == MediaKind::None && mediaKindOf(".mp3") == MediaKind::None && mediaKindOf("mp3") == MediaKind::None &&
          mediaKindOf("dir.mp3/file") == MediaKind::None && mediaKindOf(".download") == MediaKind::None &&
          mediaKindOf(".download.part") == MediaKind::None);
    CHECK(isVideo(MediaKind::VideoConvert) && !isVideo(MediaKind::Audio));

    // First bytes.
    CHECK(sniffText("OggS\x00\x02") == ".ogg" && sniffText("ID3\x04") == ".mp3" && sniffText("fLaC") == ".flac");
    CHECK(sniffText("RIFF\x24\x08\x00\x00WAVEfmt ") == ".wav" && sniffText("RIFF\x24\x08\x00\x00" "AVI LIST") == ".avi");
    CHECK(sniff({0xFF, 0xFB, 0x90, 0x64}) == ".mp3" && sniff({0xFF, 0xF1, 0x50, 0x80}) == ".aac");
    CHECK(sniff({0x00, 0x00, 0x01, 0xBA, 0x44}) == ".mpg" && sniff({0x1A, 0x45, 0xDF, 0xA3}) == ".webm");
    CHECK(sniffText("\x00\x00\x00\x20" "ftypisom") == ".mp4" && sniffText("\x00\x00\x00\x20" "ftypM4A ") == ".m4a");
    CHECK(sniffText("<!DOCTYPE html>") == "" && sniffText("") == "" && sniff({0xFF}) == "");

    // Names links give.
    CHECK(mediaNameFromUrl("https://example.com/music/Life%20Letters.mp3") == "Life Letters.mp3");
    CHECK(mediaNameFromUrl("https://example.com/a/b.ogg?token=1&x=2#t=3") == "b.ogg");
    CHECK(mediaNameFromUrl("https://example.com") == "" && mediaNameFromUrl("https://example.com/") == "");
    CHECK(mediaNameFromUrl("https://example.com/..%2F..%2Fevil.mp3") == "_.._evil.mp3");
    CHECK(mediaNameFromUrl("https://example.com/a%3Ab%7Cc.wav") == "a_b_c.wav");
    CHECK(mediaNameFromUrl("https://example.com/CON.mp3") == "_CON.mp3" && mediaNameFromUrl("https://example.com/con") == "_con");
    CHECK(mediaNameFromUrl("https://example.com/%C3%A9t%C3%A9.mp3") == "\xC3\xA9t\xC3\xA9.mp3");
    const std::string longName = mediaNameFromUrl("https://example.com/" + std::string(300, 'a') + ".mp3");
    CHECK(longName.size() <= 120 && longName.size() > 100 && longName.substr(longName.size() - 4) == ".mp3");
    CHECK(mediaNameFromUrl("https://example.com/watch") == "watch");

    // The folder: media files only, two folders deep, by name; free names.
    namespace fs = std::filesystem;
    const char* tmp = std::getenv("TMPDIR");
    const fs::path dir = fs::path(tmp ? tmp : "/tmp") / "gh_media_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "sub" / "deeper" / "deepest", ec);
    for (const char* f : {"b.mp3", "A.ogg", "c.txt", "sub/v.mpg", "sub/deeper/x.wav", "sub/deeper/deepest/y.wav", ".download"})
        std::ofstream(dir / f) << "x";
    const std::vector<std::string> l = listMedia(dir.string());
    CHECK(l.size() == 4);
    if (l.size() == 4) {
        CHECK(fs::path(l[0]).filename() == "A.ogg" && fs::path(l[1]).filename() == "b.mp3");
        CHECK(fs::path(l[2]).filename() == "x.wav" && fs::path(l[3]).filename() == "v.mpg");
    }
    CHECK(listMedia((dir / "missing").string()).empty());
    CHECK(fs::path(freeMediaPath(dir.string(), "new.mp3")).filename() == "new.mp3");
    CHECK(fs::path(freeMediaPath(dir.string(), "b.mp3")).filename() == "b (2).mp3");
    std::ofstream(dir / "b (2).mp3") << "x";
    CHECK(fs::path(freeMediaPath(dir.string(), "b.mp3")).filename() == "b (3).mp3");
    fs::remove_all(dir, ec);

    CHECK(mediaClock(0) == "0:00" && mediaClock(5.9) == "0:05" && mediaClock(187) == "3:07" && mediaClock(3723) == "1:02:03");
    CHECK(mediaClock(-4) == "0:00" && mediaClock(std::numeric_limits<double>::quiet_NaN()) == "0:00");
}
