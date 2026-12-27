// MOD songs through raylib's jar_mod (see audio_tracker.h): only the
// declarations of jar_mod.h here, its code being in raylib's raudio.c.
#include "audio_tracker.h"

#include <stdbool.h>
#include <stdlib.h>

#include "jar_mod.h"

struct gh_mod_song {
    jar_mod_context_t ctx;
};

gh_mod_song* gh_mod_open(const char* path, unsigned long long* frames) {
    if (frames) *frames = 0;
    gh_mod_song* s = (gh_mod_song*)calloc(1, sizeof *s);
    if (!s) return NULL;
    if (!jar_mod_init(&s->ctx)) {
        free(s);
        return NULL;
    }
    if (jar_mod_load_file(&s->ctx, path) == 0) {
        jar_mod_unload(&s->ctx);  // what a file it could not read left
        free(s);
        return NULL;
    }
    const unsigned long long n = jar_mod_max_samples(&s->ctx);  // once through the song, then back to its start
    if (n == 0) {
        gh_mod_close(s);
        return NULL;
    }
    if (frames) *frames = n;
    return s;
}

void gh_mod_fill(gh_mod_song* s, short* stereo, unsigned long frames) {
    if (s && frames) jar_mod_fillbuffer(&s->ctx, stereo, frames, NULL);
}

void gh_mod_rewind(gh_mod_song* s) {
    if (s) jar_mod_seek_start(&s->ctx);
}

void gh_mod_close(gh_mod_song* s) {
    if (!s) return;
    jar_mod_unload(&s->ctx);
    free(s);
}
