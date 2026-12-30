// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// God's Hand of Principality and Demise - entry point.
#include "app.hpp"

#if defined(GH_IOS)
#include "SDL_main.h"  // iPhone and iPad: UIKit starts first, and SDL2main calls this main (as SDL_main)
#endif

#ifdef GH_ENABLE_GHX
#include "ghx_wr_create.hpp"
#endif
int main(int argc, char** argv) {
#ifdef GH_ENABLE_GHX
    if(argc==4 && std::strcmp(argv[1],"--convert")==0 && gh::endsWithI(argv[2],".jsonl") && gh::endsWithI(argv[3],".ghx5wr"))
        return gh::wrCommand(argv[2],argv[3]);
    if(argc>1 && std::strcmp(argv[1],"--create-ghxwr")==0)
        return argc==4 ? gh::wrCommand(argv[2],argv[3]) : 2;
#endif
    return gh::App::start(argc, argv);
}
