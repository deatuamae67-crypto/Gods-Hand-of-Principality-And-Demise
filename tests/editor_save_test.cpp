// Filesystem failures must not leave the editor's chart formats out of sync.
#include "editor_save.hpp"
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using gh::editor_files::Save;

static void check(bool ok) {
    if (!ok) throw std::runtime_error("editor save test failed");
}
static void write(const fs::path& path, const char* text) {
    std::ofstream out(path);
    out << text;
    out.close();
    check(bool(out));
}
static std::string read(const fs::path& path) {
    std::string text;
    std::ifstream in(path);
    std::getline(in, text);
    check(bool(in));
    return text;
}

int main(int argc, char** argv) {
    if (argc != 2 || !fs::create_directory(argv[1])) return 1;
    const fs::path dir = argv[1];
    const auto json = dir / "chart.json", binary = dir / "chart.ghc", events = dir / "events.json", old = dir / "chart.GHB";
    write(json, "original");
    write(binary, "binary");
    write(old, "legacy");
    write(dir / "chart.json.bak", "earliest");
    // Simulate a lost staged file. JSON installs first, GHC publication
    // fails, then both originals and the displaced chart must return.
    bool failed = false;
    try {
        Save save;
        write(save.stage(json), "edited");
        const auto staged = save.stage(binary);
        write(staged, "edited-binary");
        fs::remove(staged);
        save.displace(old);
        save.commit();
    } catch (const fs::filesystem_error&) {
        failed = true;
    }
    check(failed && read(json) == "original" && read(binary) == "binary" && read(old) == "legacy");
    check(read(dir / "chart.json.bak") == "earliest" && !fs::exists(dir / "chart.ghc.bak"));
    check(!fs::exists(dir / "chart.GHB.bak"));
    // A new file has no previous version to restore.
    failed = false;
    try {
        Save save;
        write(save.stage(events), "new");
        save.stage(json);
        save.commit();
    } catch (const fs::filesystem_error&) {
        failed = true;
    }
    check(failed && !fs::exists(events) && read(json) == "original");
    // Existing backups are not overwritten or removed, including at the former limit.
    for (int i = 1; i < 1000; ++i)
        write(dir / ("chart.GHB.bak" + (i == 1 ? std::string() : std::to_string(i))), "keep");
    {
        Save save;
        write(save.stage(json), "edited");
        write(save.stage(binary), "updated");
        write(save.stage(events), "events");
        save.displace(old);
        save.commit();
    }
    check(read(json) == "edited" && read(binary) == "updated" && read(events) == "events");
    check(!fs::exists(old) && read(dir / "chart.GHB.bak1000") == "legacy");
    check(read(dir / "chart.GHB.bak999") == "keep" && read(dir / "chart.GHB.bak") == "keep");
    check(read(dir / "chart.json.bak") == "earliest" && read(dir / "chart.ghc.bak") == "binary");
    for (const auto& entry : fs::directory_iterator(dir))
        check(entry.is_regular_file());
    fs::remove_all(dir);
    std::cout << "Editor save rollback, original backups and publication passed\n";
}
