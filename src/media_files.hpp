// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The media player's files (issue #114: "Implement metrolist to the engine,
// so that people can listen to their fav song or see their fav videos while
// doing whatever they're doing on the engine"): what a file is by its name or
// its first bytes, the media folder's list, and the name a direct link's file
// is saved under. No window or sound here: tested on their own.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace gh {

// Issue #219: a song's tracks (Inst, Voices) play in every kind below: the
// game's own decoders read Ogg Vorbis, FLAC, WAV, AIFF, MP3, QOA, XM and MOD;
// the system's (Android, Windows) AAC, M4A, Opus, WMA and the rest; ffmpeg,
// when the computer has it, anything else.
enum class MediaKind {
    None,
    Audio,         // the media player plays it as it is: .ogg, .mp3, .wav, .flac, .qoa, .xm, .mod
    AudioConvert,  // the media player converts it once with ffmpeg: .m4a, .aac, .opus, .wma, .aiff...
    Video,         // played as it is: MPEG-1 (.mpg, .mpeg)
    VideoConvert,  // the system's decoders, else converted once with ffmpeg: .mp4, .webm, .mov, .mkv, .avi...
};
MediaKind mediaKindOf(std::string_view name);
inline bool isVideo(MediaKind k) { return k == MediaKind::Video || k == MediaKind::VideoConvert; }
// A song's track by its name: any sound file of the kinds above.
inline bool isSongAudioName(std::string_view name) {
    const MediaKind k = mediaKindOf(name);
    return k == MediaKind::Audio || k == MediaKind::AudioConvert;
}

// What the first bytes of a file say it is, as an extension (".ogg",
// ".mp4"...); "" when they say nothing known.
std::string mediaExtFromBytes(const unsigned char* bytes, size_t n);

// The file name the last part of a link gives: decoded (%20 a space), with
// no folders, nothing a file name cannot hold, and not too long; "" when
// the link names no file.
std::string mediaNameFromUrl(std::string_view url);

// The songs and videos in `folder` and its folders (two deep), by name
// (letter case aside), as paths.
std::vector<std::string> listMedia(const std::string& folder);

// `name` in `folder`, or "name (2).ext", "name (3).ext"... when that is taken.
std::string freeMediaPath(const std::string& folder, const std::string& name);

// Seconds as the player shows them: 0:05, 3:07, 1:02:03.
std::string mediaClock(double seconds);

}  // namespace gh
