// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// God's Hand of Principality and Demise - entry point.
#include "app.hpp"

#if defined(GH_IOS)
#include "SDL_main.h"  // iPhone and iPad: UIKit starts first, and SDL2main calls this main (as SDL_main)
#endif

int main(int argc, char** argv) { return gh::App::start(argc, argv); }
