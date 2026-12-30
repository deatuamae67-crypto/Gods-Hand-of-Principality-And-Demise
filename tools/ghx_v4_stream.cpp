#include "ghx_split.hpp"
#include <iostream>
#include <string>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
namespace gh { void streamMaximumV4(const std::string&, std::ostream&); }

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    if (std::string(argv[1]) == "--fixture") {
        gh::StreamedNotes sn;
        gh::StreamedNote a, b;
        a.time = 100.125; a.setNoteData(3);
        b.time = 100.25; b.setNoteData(2);
        sn.notes = {a, a, b};
        sn.rangeStart = {0, 3};
        sn.rawCount = 3;
        gh::setGhxSplitCodec(gh::GhxSplitCodec::Max);
        std::string err;
        if (!gh::writeSplitGhx("fixture-v4.ghx", R"({"song":{"song":"fixture","bpm":120,"speed":1,"notes":[{"mustHitSection":true,"lengthInSteps":16,"sectionNotes":[{"__gh_stream":0}]}]}})", sn, err, nullptr)) {
            std::cerr << err << '\n';
            return 1;
        }
        return 0;
    }
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 3;
#endif
    try {
        std::ios::sync_with_stdio(false);
        std::cout.exceptions(std::ios::badbit | std::ios::failbit);
        gh::streamMaximumV4(argv[1], std::cout);
        std::cout.flush();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
