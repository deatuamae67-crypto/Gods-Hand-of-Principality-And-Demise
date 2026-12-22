// Pulseforge Rewrite's stand-in for zlib in the GHX decoder and writer:
// miniz's zlib-compatible names (inflate, deflate and friends).
#pragma once
#include "miniz.h"
// The GHX sources have functions of their own named compress and uncompress
// (a member, a lambda); they never call zlib's.
#undef compress
#undef uncompress
