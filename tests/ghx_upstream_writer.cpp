// Build only against the pinned 2.8.0 engine, in an isolated CI checkout.
#include "ghx_chart.hpp"
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    gh::StreamedNotes notes;
    std::string skeleton, saved, error;
    if (!gh::streamChartSkeleton(argv[1], skeleton, notes, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    // Exercise the real revision-3 writer without a billion-note CI fixture.
    gh::setGhxListedPast(1000);
    gh::GhxWriteStats stats;
    if (!gh::writeOwnChart(argv[2], skeleton, notes, saved, error, &stats) ||
        !stats.listed || stats.asGhc || stats.countedOnce || stats.leftOut ||
        stats.blocks < 2 || saved != argv[2]) {
        std::cerr << "upstream listed write failed " << error << '\n';
        return 1;
    }
    std::cout << stats.notes << ' ' << stats.blocks << '\n';
}
