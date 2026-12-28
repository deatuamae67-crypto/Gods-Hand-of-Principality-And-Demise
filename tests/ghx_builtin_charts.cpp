// Produce local reference files only, using the game's own composer and writers.
#include "composer.hpp"
#include "count_charts.hpp"
#include "ghx_split.hpp"
#include "json_merge.hpp"
#include "thr_chart.hpp"

#include <filesystem>
#include <iostream>

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    // The .ghx files go to GHX's own readers (strict_storage_research.py,
    // ghx-edit, ghx-paged-play), which read the records layout alone.
    gh::setGhxLayout(gh::GhxLayout::Records);
    if (argc != 2 || !fs::create_directory(argv[1])) {
        std::cerr << "Provide a fresh output directory\n";
        return 1;
    }
    for (const auto& song : gh::builtinSongs()) {
        auto composition = gh::compose(song, false);
        if (!composition) return 1;
        for (const auto& diff : song.diffs) {
            gh::Chart chart;
            if (!gh::buildChart(song, *composition, diff, chart)) return 1;
            const auto base = (fs::path(argv[1]) / (song.id + "-" + diff)).string();
            std::string err;
            if (!gh::writeChartAsJson(base + ".json", chart, err) ||
                !gh::writeChartAsGhc(base + ".ghc", chart, err) ||
                !gh::writeChartAsGhb(base + ".ghb", chart, err) ||
                !gh::writeGhn(base + ".ghn", chart, err) ||
                !gh::writeThrChart(base + ".thr", chart, err) ||
                !gh::convertChart(base + ".json", base + ".ghx", err)) {
                std::cerr << song.id << " " << diff << " " << err << "\n";
                return 1;
            }
        }
    }
}
