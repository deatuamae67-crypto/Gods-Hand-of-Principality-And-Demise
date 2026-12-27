// MOD songs (issue #219) through raylib's jar_mod, compiled into raudio.c.
// jar_mod.h is C: a line of it starts with `module`, which C++20 compilers
// read as a module declaration (MSVC does), so it is included only by
// audio_tracker.c and the C++ side sees these few functions.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gh_mod_song gh_mod_song;

// The MOD file at path (a local file: jar_mod reads it by name), and its
// length in stereo frames at gh_mod_rate; NULL when it is not one jar_mod plays.
gh_mod_song* gh_mod_open(const char* path, unsigned long long* frames);
void gh_mod_fill(gh_mod_song* s, short* stereo, unsigned long frames);  // the next frames, 16-bit stereo
void gh_mod_rewind(gh_mod_song* s);                                     // back to the start
void gh_mod_close(gh_mod_song* s);
enum { gh_mod_rate = 48000 };  // jar_mod's own

#ifdef __cplusplus
}
#endif
