// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The game's own chart format, .ghx (issue #114): the GHX repository's
// reference files read by its strict reader; the verified exports (a record
// for each note of the source); every note of a chart counting more listed one
// by one (2.9.0: no file the game writes keeps notes counting for more), past
// a billion too (issue #124); damaged files turned away; old formats to .ghx.

#if defined(GH_ENABLE_GHX) || defined(GH_GHX_PORTABLE_READER)
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "chart.hpp"
#include "chart_binary.hpp"
#include "chart_stream.hpp"
#include "common.hpp"
#include "count_charts.hpp"
#include "ghx_chart.hpp"
#include "ghx_layered.hpp"
#ifdef GH_ENABLE_GHX
#include "ghx_editor.hpp"
#endif
#include "ghx_listed.hpp"
#include "ghx_split.hpp"
#include "json.hpp"
#include "ghx/reader.hpp"
#include "ghx/temporal.hpp"
#include "sniff.hpp"
#include "sha256.hpp"
#include "zst_file.hpp"
#include "zst_pack.hpp"
#include "miniz.h"
#include "zstd.h"

using namespace gh;
namespace fs = std::filesystem;

extern int g_fail, g_pass;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

#include "ghx_vectors.inc"

std::string unhex(const char* h) {
    auto v = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    std::string out;
    for (size_t i = 0; h[i] && h[i + 1]; i += 2) out += char(v(h[i]) << 4 | v(h[i + 1]));
    return out;
}
std::string str(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(bytes.data(), std::streamsize(bytes.size()));
}
std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The notes as the JSON reader keeps them: each one, its stack, type and alt.
bool sameStreamed(const StreamedNotes& a, const StreamedNotes& b, std::string& why) {
    if (a.rangeStart != b.rangeStart) {
        why = "the arrays of notes differ";
        return false;
    }
    if (a.notes.size() != b.notes.size() || a.rawCount != b.rawCount) {
        why = std::to_string(a.notes.size()) + " notes (" + std::to_string(a.rawCount) + ") against " + std::to_string(b.notes.size()) +
              " (" + std::to_string(b.rawCount) + ")";
        return false;
    }
    auto type = [](const StreamedNotes& s, const StreamedNote& n) { return n.typeIdx() ? s.types[n.typeIdx() - 1] : std::string(); };
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const StreamedNote &x = a.notes[i], &y = b.notes[i];
        if (x.time != y.time || x.length != y.length || x.noteData() != y.noteData() || x.stack != y.stack || x.alt() != y.alt() ||
            type(a, x) != type(b, y) || !(a.countAt(i) == b.countAt(i))) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "note %zu: %.17g lane %d against %.17g lane %d", i, x.time, x.noteData(), y.time, y.noteData());
            why = buf;
            return false;
        }
    }
    return true;
}

// The chart as played: every note, event, section, tempo and field.
bool sameChart(const Chart& a, const Chart& b, std::string& why) {
    if (a.notes.size() != b.notes.size()) {
        why = std::to_string(a.notes.size()) + " chart notes against " + std::to_string(b.notes.size());
        return false;
    }
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const Note &x = a.notes[i], &y = b.notes[i];
        if (x.time != y.time || x.lane != y.lane || x.side != y.side || x.length != y.length || !(a.countOf(x) == b.countOf(y)) ||
            x.flags != y.flags || x.kind != y.kind || x.type != y.type) {
            why = "chart note " + std::to_string(i);
            return false;
        }
    }
    if (a.noteTypes != b.noteTypes) {
        why = "note types";
        return false;
    }
    if (a.events.size() != b.events.size()) {
        why = std::to_string(a.events.size()) + " events against " + std::to_string(b.events.size());
        return false;
    }
    for (size_t i = 0; i < a.events.size(); ++i)
        if (a.events[i].timeMs != b.events[i].timeMs || a.events[i].name != b.events[i].name || a.events[i].v1 != b.events[i].v1 ||
            a.events[i].v2 != b.events[i].v2) {
            why = "event " + std::to_string(i);
            return false;
        }
    if (a.sections.size() != b.sections.size() || a.tempo.size() != b.tempo.size() || a.focus.size() != b.focus.size()) {
        why = "sections or tempo";
        return false;
    }
    for (size_t i = 0; i < a.tempo.size(); ++i)
        if (a.tempo[i].timeMs != b.tempo[i].timeMs || a.tempo[i].bpm != b.tempo[i].bpm) {
            why = "tempo " + std::to_string(i);
            return false;
        }
    if (a.title != b.title || a.speed != b.speed || a.player != b.player || a.opponent != b.opponent || a.gf != b.gf ||
        a.stage != b.stage || a.keys != b.keys || a.songExtras != b.songExtras || a.autoCharted != b.autoCharted) {
        why = "the song's fields";
        return false;
    }
    if (!(a.playerNotes == b.playerNotes) || !(a.opponentNotes == b.opponentNotes)) {
        why = "the counts";
        return false;
    }
    return true;
}


// A chart against the same read back from a .ghx that lists each of its
// notes: a note counting n comes back as n notes (each a record), or as one
// note counting n (a run read as one past ten million records).
bool sameListed(const Chart& a, const Chart& b, std::string& why) {
    if (!(a.playerNotes == b.playerNotes) || !(a.opponentNotes == b.opponentNotes)) {
        why = "counts " + a.playerNotes.grouped() + " + " + a.opponentNotes.grouped() + " against " + b.playerNotes.grouped() + " + " +
              b.opponentNotes.grouped();
        return false;
    }
    size_t j = 0;
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const Note& x = a.notes[i];
        Count left = a.countOf(x);
        while (left > Count(0)) {
            if (j >= b.notes.size()) {
                why = "note " + std::to_string(i) + " missing";
                return false;
            }
            const Note& y = b.notes[j++];
            if (x.time != y.time || x.lane != y.lane || x.side != y.side || x.length != y.length ||
                a.noteTypes.at(x.type) != b.noteTypes.at(y.type) || b.countOf(y) > left) {
                char buf[400];
                std::snprintf(buf, sizeof buf, "note %zu: %.17g %d/%d %g \"%s\" x%s against %.17g %d/%d %g \"%s\" x%s", i, x.time, x.side,
                              x.lane, double(x.length), a.noteTypes.at(x.type).c_str(), a.countOf(x).grouped().c_str(), y.time, y.side,
                              y.lane, double(y.length), b.noteTypes.at(y.type).c_str(), b.countOf(y).grouped().c_str());
                why = buf;
                return false;
            }
            left = left - b.countOf(y);
        }
    }
    if (j != b.notes.size()) {
        why = std::to_string(b.notes.size() - j) + " notes more";
        return false;
    }
    if (a.events.size() != b.events.size() || a.title != b.title || a.autoCharted != b.autoCharted) {
        why = "events or the song's fields";
        return false;
    }
    return true;
}

#ifdef GH_ENABLE_GHX
// Strict native reference conformance is independent of the resident
// gameplay projection. The original vectors contain extra fields and
// section-paged metadata that the resident projection may not admit.
void testReferenceFiles(const fs::path& base) {
    std::vector<std::pair<uint32_t,std::string>> reference;
    unsigned revisions=0;
    for(const GhxVector& v:kGhxVectors){
        const auto f=base/(std::string(v.name)+".ghx");
        put(f,unhex(v.hex));revisions|=1u<<v.revision;
        try{
            ghx::Reader r(f);
            CHECK(r.revision()==v.revision);
            std::vector<std::pair<uint32_t,std::string>> records;
            const auto count=r.visit_all([&](const ghx::NoteRecord& n){
                records.emplace_back(n.section,std::string(n.json));
            });
            CHECK(count==r.declared_notes()&&count==22&&records.size()==count);
            if(reference.empty())reference=records;
            CHECK(records==reference);
            CHECK(records.size()>1&&records[0]==records[1]);
            CHECK(isGhxChart(str(f)));
            std::string err,sk;StreamedNotes sn;
            // Do not silently discard unsupported fields during gameplay.
            CHECK(!readGhxChart(str(f),sk,sn,err)&&!err.empty());
        }catch(const std::exception& e){std::printf("reference %s: %s\n",v.name,e.what());CHECK(false);}
    }
    CHECK(revisions==(1u<<1|1u<<2|1u<<3|1u<<4|1u<<6|1u<<8));
}

void testStrictExports(const fs::path& base){
    const auto src=base/"unit.json",dst=base/"unit.ghx";
    put(src,R"({"song":{"song":"Strict","bpm":120,"speed":1,"notes":[{"mustHitSection":true,"lengthInSteps":16,"sectionNotes":[[1.20,0,0],[1.20,0,0],[20,1,1.25],[30,4,0,"Hurt Note"]]},{"lengthInSteps":16,"sectionNotes":[]},{"lengthInSteps":16,"sectionNotes":[[3000,2,0]]}]}})");
    std::string err;GhxWriteStats st;
    const bool made=writeExplicitJsonGhx(str(src),str(dst),err,&st);
    CHECK(made&&st.notes==5&&st.total==Count(5)&&!st.asGhc&&!st.countedOnce);
    if(!made){std::printf("strict export: %s\n",err.c_str());return;}
    const auto original=slurp(dst);
    std::vector<std::pair<uint32_t,std::string>> expected={{0,"[1.20,0,0]"},{0,"[1.20,0,0]"},{0,"[20,1,1.25]"},{0,"[30,4,0,\"Hurt Note\"]"},{2,"[3000,2,0]"}};
    auto verify=[&](const fs::path& path,bool exact){
        try{
            ghx::Reader r(path);
            std::vector<std::pair<uint32_t,std::string>> records;
            CHECK(r.visit_all([&](const ghx::NoteRecord& n){records.emplace_back(n.section,std::string(n.json));})==5);
            CHECK(r.declared_notes()==5&&records.size()==expected.size());
            if(exact)CHECK(records==expected);
            if(records.size()>=2)CHECK(records[0]==records[1]);
            return r.note_region_end();
        }catch(const std::exception& e){std::printf("verification: %s\n",e.what());CHECK(false);return uint64_t(0);}
    };
    const auto end=verify(dst,true);
    // Saved again over itself: written beside it and moved over it once
    // verified (2.9.0), the same bytes.
    CHECK(writeExplicitJsonGhx(str(src),str(dst),err)&&slurp(dst)==original);
    Chart chart;
    const bool loaded=loadGhxChart(str(dst),"Normal",chart,err);
    CHECK(loaded&&chart.preserveIndividualNotes&&chart.notes.size()==5&&chart.rawNoteCount==Count(5)&&!chart.compressedSpam);
    if(loaded){for(const auto& n:chart.notes)CHECK(n.count32()==1&&!(n.flags&kFlagBigCount));}
    std::string skeleton;StreamedNotes sn;
    const bool read=readGhxChart(str(dst),skeleton,sn,err);
    CHECK(read&&sn.preserveIndividualNotes&&sn.notes.size()==5&&sn.rawCount==5);
    if(!read)return;
    const auto next=base/"roundtrip.ghx";
    GhxProgress progress;setGhxProgress(&progress);
    const bool wrote=writeGhx(str(next),skeleton,sn,err,&st);
    setGhxProgress(nullptr);
    CHECK(wrote&&progress.total==5&&progress.written==5&&progress.fraction()==1.0&&
          progress.phase==GhxExportPhase::complete);
    if(wrote)verify(next,false);
    // Exact bytes are guaranteed by direct JSON import, not by an already
    // parsed floating-point engine chart. Preserve its gameplay count.
    if(wrote&&loaded){Chart again;CHECK(loadGhxChart(str(next),"Normal",again,err)&&again.notes.size()==chart.notes.size()&&again.playerNotes==chart.playerNotes&&again.opponentNotes==chart.opponentNotes);}
    const auto rejected=base/"rejected.ghx";
    GhxProgress stop;stop.cancel=true;setGhxProgress(&stop);
    const bool stopped=!writeGhx(str(rejected),skeleton,sn,err)&&err==kGhxStopped;
    CHECK(!writeExplicitJsonGhx(str(src),str(rejected),err)&&err==kGhxStopped);
    setGhxProgress(nullptr);
    CHECK(stopped&&!fs::exists(rejected));
    GhxProgress space;space.minFreeBytes=uintmax_t(-1);setGhxProgress(&space);
    CHECK(!writeExplicitJsonGhx(str(src),str(rejected),err)&&!fs::exists(rejected));
    setGhxProgress(nullptr);
    // Notes counting more (a stack, compressed spam): each one listed, a
    // record of its own (2.9.0) - never a file of notes counting for more.
    sn.notes.front().stack=2;
    {GhxWriteStats ls;CHECK(writeGhx(str(base/"stacked.ghx"),skeleton,sn,err,&ls)&&ls.notes==6&&ls.total==Count(6));
     ghx::Reader r(base/"stacked.ghx");CHECK(r.declared_notes()==6);}
    sn.notes.front().stack=1;
    sn.compressedSpam=true;
    {GhxWriteStats ls;CHECK(writeGhx(str(base/"spam.ghx"),skeleton,sn,err,&ls)&&ls.notes==5);
     std::string sk;StreamedNotes back;CHECK(readGhxChart(str(base/"spam.ghx"),sk,back,err)&&!back.compressedSpam&&back.rawCount==5);}
    sn.compressedSpam=false;
    // Each stack once would leave notes out: refused.
    CHECK(!writeGhx(str(rejected),skeleton,sn,err,nullptr,true)&&!fs::exists(rejected));
    std::string saved;
    CHECK(!convertLegacyToGhx(str(base/"legacy.ghc"),saved,err));  // no such file
    if(loaded){
        Chart grouped=chart;
        grouped.setCount(grouped.notes.front(),Count(1000));
        GhxWriteStats gs;
        CHECK(writeChartAsOwn(str(base/"grouped.ghx"),grouped,saved,err,&gs)&&gs.notes==1004&&gs.total==Count(1004));
        {Chart g;CHECK(loadChartFile(str(base/"grouped.ghx"),"Normal",g,err)&&g.notes.size()==1004&&g.playerNotes+g.opponentNotes==Count(1004));}
        // The old binary chart of the same, back to a .ghx: every note listed.
        CHECK(writeChartAsOwnGhc(str(base/"legacy.ghc"),grouped,err)&&convertLegacyToGhx(str(base/"legacy.ghc"),saved,err,&gs)&&
              saved==str(base/"legacy.ghx")&&gs.total==Count(1004));
        // SNIFF writes to a private file. Interrupting its callback must
        // close the file even on Windows, so the transaction can remove it.
        fs::path staging;
        bool cancelled=false;
        try{
            exportGeneratedGhx(rejected,chart.notes.size(),[&](const fs::path& p){
                staging=p;
                writeSniffJson(str(p),chart,err,[](uint64_t){throw std::runtime_error(kGhxStopped);});
            });
        }catch(const std::runtime_error& ex){cancelled=std::string(ex.what())==kGhxStopped;}
        CHECK(cancelled&&!staging.empty()&&!fs::exists(staging.parent_path())&&!fs::exists(rejected));
    }
    // A corrupted source cannot be loaded from a stale grouped-note cache.
    const std::string cache=chartCacheDir();setChartCacheDir(str(base/"cache"));
    setGhxCacheThreshold(0);
    if(loaded){Chart warm;CHECK(loadChartFile(str(dst),"Normal",warm,err));}
    if(original.size()>100&&end>9&&end<original.size()){
        for(size_t at:{size_t(9),size_t(end-1),size_t(end),original.size()-1}){
            std::string bad=original;bad[at]^=char(0x5a);
            const auto file=base/"damaged.ghx";put(file,bad);
            std::string sk;StreamedNotes damaged;
            CHECK(!readGhxChart(str(file),sk,damaged,err));
        }
        const auto stamp=fs::last_write_time(dst);
        auto bad=original;bad[size_t(end-1)]^=char(0x5a);put(dst,bad);fs::last_write_time(dst,stamp);
        Chart damaged;CHECK(!loadChartFile(str(dst),"Normal",damaged,err));
        put(dst,original);
    }else CHECK(false);
    setChartCacheDir(cache);setGhxCacheThreshold(0.1);
    put(base/"truncated.ghx",original.substr(0,original.size()-20));
    Chart truncated;CHECK(!loadGhxChart(str(base/"truncated.ghx"),"Normal",truncated,err));
    CHECK(!isGhxChart(str(src)));
}

#endif

// The game's writer on the reference JSON: one record a note (22: the 21
// notes and the element with an object in it, kept as it is), read back the
// same, damage caught, a revision it does not know turned away.
void testEngineWriter(const fs::path& base) {
    put(base / "basic.json", kGhxBasicJson);
    std::string sj, err;
    StreamedNotes nj;
    CHECK(streamChartSkeleton(str(base / "basic.json"), sj, nj, err));
    Chart cj;
    CHECK(parseChartStreamed(sj, nj, "Normal", cj, err) && cj.title == "Edge \xC3\x91o\xC3\xB1o \xE2\x99\xAA" && !cj.notes.empty());
    // The same notes as a .ghx's gameplay reads its records: each one a note
    // of its own, a hold as long as written (2.8.0's GHX integration).
    Chart gj;
    {
        StreamedNotes ng = nj;
        ng.preserveIndividualNotes = true;
        CHECK(parseChartStreamed(sj, ng, "Normal", gj, err));
    }
    GhxWriteStats st;
    const bool wrote = writeGhx(str(base / "engine.ghx"), sj, nj, err, &st);
    if (!wrote || st.notes != 22 || st.blocks != 1)
        std::printf("    engine.ghx: %s, %llu notes of %llu, %llu blocks\n", wrote ? "written" : err.c_str(), (unsigned long long)st.notes,
                    (unsigned long long)nj.rawCount, (unsigned long long)st.blocks);
    CHECK(wrote && st.notes == 22 && nj.rawCount == 21 && st.blocks == 1 && st.bytes == fs::file_size(base / "engine.ghx"));
    {
        std::string sw, why;
        StreamedNotes nw;
        Chart cw;
        const bool read = readGhxChart(str(base / "engine.ghx"), sw, nw, err) && parseChartStreamed(sw, nw, "Normal", cw, err);
        CHECK(read && sameListed(gj, cw, why));
        if (!read) std::printf("    engine.ghx not read: %s\n", err.c_str());
        if (read && !sameListed(gj, cw, why)) std::printf("    engine.ghx: %s\n", why.c_str());
    }
    const std::string bytes = slurp(base / "engine.ghx");
    CHECK(bytes.size() > 120 && bytes.compare(0, 4, "GHX1") == 0 && bytes[4] == 1 && bytes.compare(8, 4, "BLK1") == 0);
    for (size_t at : {size_t(8 + 52 + 3), bytes.size() / 2, bytes.size() - 60, bytes.size() - 2}) {
        std::string bad = bytes;
        bad[at] = char(bad[at] ^ 0x5A);
        put(base / "bad.ghx", bad);
        std::string sb;
        StreamedNotes nb;
        CHECK(!readGhxChart(str(base / "bad.ghx"), sb, nb, err) && !err.empty());
    }
    put(base / "cut.ghx", bytes.substr(0, bytes.size() - 20));
    {
        std::string sb;
        StreamedNotes nb;
        CHECK(!readGhxChart(str(base / "cut.ghx"), sb, nb, err));
    }
    std::string future = bytes;
    future[4] = 99;  // a revision this reader does not know
    put(base / "future.ghx", future);
    CHECK(!isGhxChart(str(base / "future.ghx")) && !isGhxChart(str(base / "basic.json")));
}


// Charts the writer has to think about: stacks past a reader's 255, alt and
// types together, old events among the notes, invalid text, a Psych 1.0
// chart with no "song" around it, and more notes than a .ghx lists.
void testWriter(const fs::path& base) {
    std::string err;
    std::string json = "{\"song\":{\"song\":\"Bad \xFF\xFE name\",\"bpm\":175,\"speed\":3.1,\"player1\":\"bf\",\"player2\":\"dad\","
                       "\"events\":[],\"notes\":[";
    for (int s = 0; s < 6; ++s) {
        json += std::string(s ? "," : "") + "{\"mustHitSection\":" + (s % 2 ? "true" : "false") + ",\"sectionNotes\":[";
        bool first = true;
        auto add = [&](const std::string& n) {
            json += (first ? "" : ",") + n;
            first = false;
        };
        const int t0 = s * 1371;
        if (s == 1)
            for (int k = 0; k < 600; ++k) add("[" + std::to_string(t0) + ",2,0]");  // one stack of 600
        if (s == 2) {
            add("[" + std::to_string(t0) + ",1,0,true]");  // alt, then a typed one on it
            add("[" + std::to_string(t0) + ".5,1,0,\"Hurt Note\"]");
            add("[" + std::to_string(t0 + 10) + ",-1,\"Hey!\",\"BF\",\"0.6\"]");  // an old event among the notes
        }
        for (int k = 0; k < 40; ++k)
            add("[" + std::to_string(t0 + 20 + k * 7) + "." + std::to_string(k % 10) + "," + std::to_string(k % 8) + "," +
                (k % 5 == 0 ? "125.25" : "0") + (k % 13 == 0 ? ",\"GF Sing\"" : "") + "]");
        json += "]}";
    }
    json += "]}}";
    put(base / "writer.json", json);
    std::string sj;
    StreamedNotes nj;
    CHECK(streamChartSkeleton(str(base / "writer.json"), sj, nj, err));
    GhxWriteStats st;
    CHECK(writeGhx(str(base / "writer.ghx"), sj, nj, err, &st) && st.notes == 6 * 40 + 600 + 2 && st.eventsMoved == 1);
    // (Compared with the JSON as its streaming reader reads it, which the
    // .ghx reader follows step by step: a stack takes the first note type
    // given in it.)
    Chart a, b;
    std::string why;
    StreamedNotes ng = nj;
    ng.preserveIndividualNotes = true;  // as a .ghx's gameplay reads them
    CHECK(parseChartStreamed(sj, ng, "Normal", a, err) && loadChartFile(str(base / "writer.ghx"), "Normal", b, err));
    // The stack whose first note is an alt-animation one (`true`) and the
    // next of a type is listed as the two: the alt note, then the typed one.
    for (size_t i = 0; i < a.notes.size(); ++i)
        if (a.notes[i].time == 2742 && a.countOf(a.notes[i]) == Count(2)) {
            Note alt = a.notes[i];
            alt.type = 0;
            a.setCount(alt, Count(1));
            a.setCount(a.notes[i], Count(1));
            a.notes.insert(a.notes.begin() + std::ptrdiff_t(i), alt);
            break;
        }
    a.title = "Bad \xEF\xBF\xBD\xEF\xBF\xBD name";  // the name made valid text (below)
    // The same notes - each one of a stack a note of its own, read back -
    // the old event as one of the song's, the name made valid text.
    const bool same = sameListed(a, b, why);
    if (!same) std::printf("    writer.ghx: %s\n", why.c_str());
    CHECK(same);
    CHECK(b.events.size() == 1 && b.events[0].name == "Hey!" && b.events[0].v2 == "0.6");
    CHECK(b.title == "Bad \xEF\xBF\xBD\xEF\xBF\xBD name");
    // Written again from the .ghx: the same notes.
    {
        std::string sg;
        StreamedNotes ng;
        GhxWriteStats st2;
        Chart c2;
        CHECK(readGhxChart(str(base / "writer.ghx"), sg, ng, err) && writeGhx(str(base / "writer2.ghx"), sg, ng, err, &st2) &&
              st2.notes == st.notes && loadChartFile(str(base / "writer2.ghx"), "Normal", c2, err) && sameChart(b, c2, why));
    }
    // Psych 1.0's layout (no "song" around the chart) reads back the same.
    put(base / "root.json",
        "{\"song\":\"Root\",\"bpm\":120,\"speed\":2,\"format\":\"psych_v1\",\"player1\":\"bf\",\"player2\":\"dad\",\"events\":[[500,[[\"Hey!\",\"\",\"\"]]]],"
        "\"notes\":[{\"mustHitSection\":true,\"sectionNotes\":[[0,0,0],[250,5,100,\"Hurt Note\"]]},{\"mustHitSection\":false,\"sectionNotes\":[[2000,1,0]]}]}");
    {
        Chart r1, r2;
        std::string sr;
        StreamedNotes nr;
        CHECK(convertChartFile(str(base / "root.json"), str(base / "root.ghx")) == 0 && streamChartSkeleton(str(base / "root.json"), sr, nr, err));
        nr.preserveIndividualNotes = true;  // (its hold shorter than a step kept, as a .ghx plays it)
        CHECK(parseChartStreamed(sr, nr, "Normal", r1, err) && loadChartFile(str(base / "root.ghx"), "Normal", r2, err) &&
              sameChart(r1, r2, why) && r2.notes.size() == 3 && r2.notes[1].length == 100.0f);
    }
    // Past a billion notes: refused here (writeOwnChart lists them all).
    Chart huge;
    huge.title = "Huge";
    for (int k = 0; k < 4; ++k) {
        Note n;
        n.time = 1000 + 100.0 * k;
        n.lane = uint16_t(k);
        n.side = 1;
        huge.notes.push_back(n);
        huge.setCount(huge.notes.back(), Count(uint64_t(400000000)));
    }
    huge.finalize(120);
    // Past a billion notes writeGhx refuses (writeOwnChart lists them all,
    // below); no writer counts each of them once (2.9.0: no note left out).
    GhxWriteStats hs;
    CHECK(!writeChartAsGhx(str(base / "huge.ghx"), huge, err, &hs) && err.find("1,000,000,000") != std::string::npos &&
          !fs::exists(base / "huge.ghx") && hs.total == Count(uint64_t(1600000000)));
    // AutoChart's mark, kept through the file.
    Chart ac = huge;
    ac.notes.resize(2);
    for (Note& n : ac.notes) ac.setCount(n, Count(1));
    ac.autoCharted = true;
    ac.finalize(120);
    {
        Chart m;
        bool mark = false;
        std::string sk;
        StreamedNotes sn;
        CHECK(writeChartAsGhx(str(base / "ac.ghx"), ac, err) && readGhxChart(str(base / "ac.ghx"), sk, sn, err, &mark) && mark &&
              loadChartFile(str(base / "ac.ghx"), "Normal", m, err) && m.autoCharted && m.notes.size() == 2);
    }
    // No file left half-written.
    CHECK(!fs::exists(base / "writer.ghx.part") && !fs::exists(base / "huge.ghx.part"));
}

void testNoteShapes() {
    auto ok = [](const std::string& note) {
        try {
            ghx::validate_note_json(note);
            return true;
        } catch (const std::exception&) {
            return false;
        }
    };
    const char* good[] = {"[1,2,3]", " [ 1.5 , 0 , 0 , \"Hurt Note\" ] ", "[1,2,3,true,null,false]", "[1e3,2,-3E-2]", "[-0,0,0]",
                          "[1,2,3,\"\\u00e9\\ud83d\\ude00 \\n\\/\"]", "[1,2,3,\"\xC3\xA9\xF0\x9F\x98\x80\"]",
                          "[1,2,3,{\"a\":1}]", "[1,2,3,[4]]", "[0.25,7,0,\"\",\"x\"]",
                          // GHX 4cf43c6's compact types: null and one digit
                          "[120.00000000001,0,0,null]", "[8,1,0,9]", "[8,1,0,10]", "[1,2,3, null ]", "[1,2,3,0]",
                          "[1,2,3,0.5]", "[1,2,3,-1]"};
    for (const char* n : good) CHECK(ok(n));
    const char* bad[] = {"[1,2.5,3]", "[1,2E5,3]", "[1,2]", "[\"1\",2,3]", "[1,2,3,]", "[01,2,3]", "[1,2,3,\"\\ud800\"]",
                         "[1,2,3,\"\xC0\x80\"]", "[1,2,3,\"\xED\xA0\x80\"]", "[1,2,3,tru]", "[1,2,3] x", "[1,2,3,{\"a\":1,\"a\":2}]",
                         "[1,2,1e]", "[1,2,3,\"a\x01\"]", "[1,2,3,\"\\q\"]", "[1,2,-]", "[1,2,3", "{\"a\":[1,2,3]}", "[1,true,3]",
                         "[1,2,3,\"\\u12\"]", "[1,2,3,\"\xF4\x90\x80\x80\"]", "[.5,1,0]", "[1,2,3,nul]",
                         "[1,2,3,nullx]", "[1,2,3,01]", "[1,2,3,0x]", "[1,2,3,0.]", "[1,2,3,nullnull]", "[1,2,3,null"};
    for (const char* n : bad) CHECK(!ok(n));
    CHECK(!ok(std::string("[1,2,3,\"a\0b\"]", 13)));
}

// A block's time bounds (GHX 4cf43c6 keeps fixed-point taps as their lowest
// and highest tokens): exactly the bounds of the exact decimal arithmetic,
// for taps, holds, integers, exponents, negatives, ties spelled with trailing
// zeroes and zero; noncanonical spellings are still turned away.
void testTemporalBounds() {
    auto raw = [](std::initializer_list<const char*> notes) {
        std::string r;
        for (const char* n : notes) {
            const uint32_t len = uint32_t(std::strlen(n));
            r.append(4, '\0');
            for (int i = 0; i < 4; ++i) r += char((len >> (8 * i)) & 255);
            r += n;
        }
        return r;
    };
    using B = std::array<std::string, 3>;
    CHECK((ghx::temporal_bounds(raw({"[10.5,0,0]", "[3,1,0]", "[10.50,2,0]", "[2.25,0,100]", "[7.125,0,2.5]", "[1e1,0,0]",
                                     "[0.75,3,0]", "[-1.5,0,0]"})) == B{"-15e-1", "105e-1", "10225e-2"}));
    CHECK((ghx::temporal_bounds(raw({"[0.5,0,0]", "[0.25,1,0]", "[1.75,2,0]", "[1.7500,3,0]"})) == B{"25e-2", "175e-2", "175e-2"}));
    CHECK((ghx::temporal_bounds(raw({"[5.10,0,0]", "[5.1,1,0]"})) == B{"51e-1", "51e-1", "51e-1"}));
    CHECK((ghx::temporal_bounds(raw({"[0,0,0]", "[0.0,1,0]", "[0.000,2,0]"})) == B{"0", "0", "0"}));
    CHECK((ghx::temporal_bounds(raw({"[100,0,50]", "[120.5,1,0]"})) == B{"1e2", "1205e-1", "15e1"}));
    CHECK((ghx::temporal_bounds(raw({"[5,0,0]", "[4.99,1,0]"})) == B{"499e-2", "5e0", "5e0"}));
    CHECK((ghx::temporal_bounds(raw({"[7.5,1,0]", "[7,0,0]"})) == B{"7e0", "75e-1", "75e-1"}));
    CHECK((ghx::temporal_bounds(raw({"[123456789012345678.25,0,0]", "[123456789012345678.5,1,0]"})) ==
           B{"12345678901234567825e-2", "1234567890123456785e-1", "1234567890123456785e-1"}));
    for (const char* bad : {"[05.5,0,0]", "[00.5,0,0]", "[5.,0,0]"}) {
        bool threw = false;
        try {
            ghx::temporal_bounds(raw({"[1.5,0,0]", bad}));
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(threw);
    }
}

// SHA-256 (every .ghx block is checked with it) with the processor's own
// instructions where it has them, as the portable code gives it.
void testSha256() {
    auto hex = [](const std::string& m) {
        gh::Sha256 h;
        h.update(m.data(), m.size());
        return h.finishHex();
    };
    CHECK(hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(hex(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    uint32_t x = 12345;
    auto next = [&] {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    };
    bool same = true;
    for (int t = 0; t < 400 && same; ++t) {
        const size_t n = t < 200 ? size_t(t) : next() % 20000;
        std::string m(n, '\0');
        for (char& c : m) c = char(next());
        uint8_t ref[32];
        gh::sha256Portable(m.data(), n, ref);
        gh::Sha256 h;
        for (size_t at = 0; at < n;) {
            const size_t k = std::min<size_t>(n - at, 1 + next() % 200);
            h.update(m.data() + at, k);
            at += k;
        }
        const auto d = h.finish();
        same = std::memcmp(d.data(), ref, 32) == 0;
    }
    CHECK(same);
    std::printf("  SHA-256: %s\n", gh::sha256Accelerated() ? "the processor's instructions" : "portable");
}

// Many messages at once (a chart's first load): every way this processor
// has gives each check what the portable code says - patterns short and
// long, copies few and many (a pattern gone through again and again),
// bytes as they are, digests after any length, wrong ones found wrong -
// and two threads taking from the same messages.
void testSha256Many() {
    uint64_t x = 0x243f6a8885a308d3ull;
    auto next = [&] {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        return x;
    };
    auto bytesOf = [](const gh::Sha256Message& m) {
        std::string all;
        for (const auto& p : m.parts)
            for (uint64_t i = 0; i < p.copies; ++i) all.append(m.bytes, p.at, p.len);
        return all;
    };
    auto make = [&](std::vector<gh::Sha256Message>& ms, size_t count) {
        ms.assign(count, {});
        for (size_t i = 0; i < count; ++i) {
            gh::Sha256Message& m = ms[i];
            const int parts = i == 0 ? 0 : 1 + int(next() % 5);
            for (int k = 0; k < parts; ++k) {
                gh::Sha256Part p;
                p.len = uint32_t(1 + next() % (next() % 4 == 0 ? 2500 : 70));
                p.at = uint32_t(m.bytes.size());
                for (uint32_t b = 0; b < p.len; ++b) m.bytes.push_back(char(next()));
                const uint64_t kind = next() % 6;
                p.copies = kind == 0 ? 1 : kind == 1 ? 1500 + next() % 2000 : kind == 2 ? 0 : next() % 30;
                m.parts.push_back(p);
            }
            const std::string all = bytesOf(m);
            std::vector<uint64_t> at = {all.size()};
            for (int k = int(next() % 4); k > 0; --k) at.push_back(all.empty() ? 0 : next() % (all.size() + 1));
            if (all.size() > 130) at.insert(at.end(), {64, 119, 120, 127, 128});
            std::sort(at.begin(), at.end());
            for (uint64_t len : at) {
                gh::Sha256Check c;
                c.length = len;
                gh::sha256Portable(all.data(), size_t(len), c.digest);
                if (next() % 9 == 0) c.digest[next() % 32] ^= uint8_t(1 + next() % 255);
                m.checks.push_back(c);
            }
        }
    };
    auto expected = [](const gh::Sha256Message& m, const gh::Sha256Check& c, const std::string& all) {
        uint8_t d[32];
        gh::sha256Portable(all.data(), size_t(c.length), d);
        return std::memcmp(d, c.digest, 32) == 0;
    };
    const int ways = gh::sha256ManyWays();
    CHECK(ways >= 1);
    for (int way = 0; way < ways; ++way) {
        std::vector<gh::Sha256Message> ms;
        make(ms, 160);
        std::vector<gh::Sha256Message*> ptrs;
        for (auto& m : ms) ptrs.push_back(&m);
        std::atomic<size_t> at{0};
        gh::sha256CheckManyWith(way, ptrs.data(), ptrs.size(), at);
        bool right = true, wrongFound = false;
        for (const auto& m : ms) {
            const std::string all = bytesOf(m);
            for (const auto& c : m.checks) {
                const bool e = expected(m, c, all);
                right = right && c.ok == e;
                wrongFound = wrongFound || !e;
            }
        }
        CHECK(right);
        CHECK(wrongFound);
        if (!right) std::printf("  SHA-256 many: %s gives the wrong checks\n", gh::sha256ManyWayName(way).c_str());
    }
    // The fastest way, two threads taking from the same messages.
    std::vector<gh::Sha256Message> ms;
    make(ms, 120);
    std::vector<gh::Sha256Message*> ptrs;
    for (auto& m : ms) ptrs.push_back(&m);
    std::atomic<size_t> at{0};
    std::thread other([&] { gh::sha256CheckMany(ptrs.data(), ptrs.size(), at); });
    gh::sha256CheckMany(ptrs.data(), ptrs.size(), at);
    other.join();
    bool right = true;
    for (const auto& m : ms) {
        const std::string all = bytesOf(m);
        for (const auto& c : m.checks) right = right && c.ok == expected(m, c, all);
    }
    CHECK(right);
    std::printf("  SHA-256 many at once: %d ways, %s the fastest\n", ways, gh::sha256ManyWay().c_str());
}

// Issue #120: the game's own chart is a .ghx while a .ghx lists it, else
// the old .ghc beside it, every note counted; and a .ghx of spam - a great
// many records stacking into few notes - comes back from the chart cache.
void testOwnChartAndCache(const fs::path& base) {
    std::string err;
    // The total of stacked notes: stack bytes, and counts past them.
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        b.add(100, 0, 0, "");
        b.add(100.2, 0, 0, "");  // stacked on the first
        b.addCount(200, 1, 0, "", Count(300));                     // past a stack byte: one of `big`
        b.addCount(300, 2, 0, "", Count::allOnes(100));            // 2^100 - 1
        b.addCount(400, 3, 0, "", Count(7));
        b.finish();
        CHECK(sn.notes.size() == 4 && sn.big.size() == 2);
        Count each;
        for (size_t i = 0; i < sn.notes.size(); ++i) each += sn.countAt(i);
        CHECK(streamedTotal(sn) == each && each == Count::allOnes(100) + Count(309));
    }
    // A chart of a few notes, and the same counting four billion (stacks of a billion each).
    Chart small;
    small.title = "Own";
    small.tempo.push_back({0, 120, 0});
    for (int k = 0; k < 4; ++k) {
        Note n;
        n.time = 1000 + 250.0 * k;
        n.lane = uint16_t(k);
        n.side = 1;
        small.notes.push_back(n);
    }
    small.finalize(120);
    Chart big = small;
    for (Note& n : big.notes) big.setCount(n, Count(uint64_t(1000000000)));
    big.finalize(120);
    {
        std::string saved;
        GhxWriteStats st;
        CHECK(writeChartAsOwn(str(base / "own-small.ghx"), small, saved, err, &st) && saved == str(base / "own-small.ghx") &&
              !st.asGhc && st.total == Count(4) && fs::exists(base / "own-small.ghx"));
        // Past a billion notes: every one listed all the same (issue #124),
        // revision 3 - each block of a long run a frame of about a hundred
        // bytes, the same frame block after block.
        CHECK(writeChartAsOwn(str(base / "own-big.ghx"), big, saved, err, &st) && saved == str(base / "own-big.ghx") && !st.asGhc &&
              st.listed && st.notes == 4000000000ull && st.total == Count(uint64_t(4000000000ull)) && st.bytes == fileSize(saved) &&
              st.bytes < 16000000 && !fs::exists(base / "own-big.ghc"));
        {
            ghx::Reader r(base / "own-big.ghx");
            CHECK(r.revision() == 3 && r.declared_notes() == 4000000000ull && r.blocks() > 4096 && r.blocks() == st.blocks);
        }
        Chart back;
        CHECK(loadChartFile(saved, "Normal", back, err) && back.notes.size() == 4 && back.playerNotes == Count(uint64_t(4000000000ull)) &&
              !back.compressedSpam && back.countOf(back.notes[3]) == Count(uint64_t(1000000000)));
        // The .ghc asked for (Save as .ghc, issue #122): every note listed
        // too (2.9.0: no file the game writes keeps notes counting for
        // more) - four billion of them in about twenty megabytes (a block of
        // one note's notes the same as the one before it is packed once, at
        // what deflate packs it to), read back as the four stacks they are.
        {
            GhxWriteStats gst;
            CHECK(writeChartAsOwnGhc(str(base / "asked.ghc"), big, err, &gst) && gst.asGhc && gst.total == Count(uint64_t(4000000000ull)) &&
                  gst.notes == 4000000000ull && gst.bytes == fileSize(str(base / "asked.ghc")) && gst.bytes < 24000000);
            Chart askedBack;
            CHECK(loadChartFile(str(base / "asked.ghc"), "Normal", askedBack, err) && askedBack.playerNotes == big.playerNotes &&
                  askedBack.notes.size() == 4 && !askedBack.compressedSpam &&
                  askedBack.countOf(askedBack.notes[2]) == Count(uint64_t(1000000000)));
            CHECK(writeChartAsOwnGhc(str(base / "asked-small.ghc"), small, err, &gst) && gst.total == Count(4) && gst.notes == 4);
            // Compressed spam (notes worth three): listed, each a note.
            Chart spamSmall = small;
            for (Note& n : spamSmall.notes) spamSmall.setCount(n, Count(3));
            spamSmall.compressedSpam = true;
            CHECK(writeChartAsOwnGhc(str(base / "spam-small.ghc"), spamSmall, err, &gst) && gst.notes == 12);
            std::string sk;
            StreamedNotes sn;
            CHECK(readBinaryChart(str(base / "spam-small.ghc"), sk, sn, err) && sn.rawCount == 12 && sn.notes.size() == 4 &&
                  !sn.compressedSpam && sn.big.empty());
            Chart ss;
            CHECK(loadChartFile(str(base / "spam-small.ghc"), "Normal", ss, err) && ss.playerNotes == Count(12) && !ss.compressedSpam);
        }
        // A chart of compressed spam (iutk .bin counts) past a billion: each
        // writer lists its notes.
        Chart spam = big;
        spam.compressedSpam = true;
        CHECK(writeChartAsGhc(str(base / "spam.ghc"), spam, err) && fs::exists(base / "spam.ghc"));
        CHECK(writeChartAsOwn(str(base / "spam.ghx"), spam, saved, err, &st) && st.listed && saved == str(base / "spam.ghx"));
        // More than the disk holds listed, or than a file can be (8 EiB):
        // nothing is written (never a file of notes counting for more), and
        // why. Any number of notes is listed (2.9.1: 2^64 and more too):
        // only their size can stop it.
        Chart vast = small;
        Count c64;
        CHECK(Count::parseExpr("2^64", c64));
        vast.setCount(vast.notes[0], c64);
        vast.finalize(120);
        CHECK(!writeChartAsOwn(str(base / "vast.ghx"), vast, saved, err, &st) && st.tooBig && !st.asGhc &&
              st.whyTooBig.find("would take about") != std::string::npos && st.whyTooBig.find("2^64") == std::string::npos &&
              st.whyTooBig.find("more than a file can be") == std::string::npos && st.estimate > 1000000000000000ull &&
              !fs::exists(base / "vast.ghx") && !fs::exists(base / "vast.ghc"));
        for (const char* n : {"2^80", "2^65536-1"}) {
            Chart beyond = small;
            Count cb;
            CHECK(Count::parseExpr(n, cb));
            beyond.setCount(beyond.notes[0], cb);
            beyond.finalize(120);
            const bool refused = !writeChartAsOwn(str(base / "beyond.ghx"), beyond, saved, err, &st) && st.tooBig &&
                                 st.whyTooBig.find("more than a file can be (8 EiB)") != std::string::npos &&
                                 st.whyTooBig.find(cb.bits() > 1000 ? "10^19,7" : " EB") != std::string::npos &&
                                 !fs::exists(base / "beyond.ghx") && !fs::exists(base / "beyond.ghx.part");
            CHECK(refused);
            if (!refused) std::printf("    %s: %s\n", n, st.whyTooBig.c_str());
        }
        Chart wide = small;
        wide.setCount(wide.notes[0], Count(uint64_t(1) << 62));
        wide.finalize(120);
        CHECK(!writeChartAsOwn(str(base / "wide.ghx"), wide, saved, err, &st) && st.tooBig && !st.asGhc &&
              st.whyTooBig.find("would take about") != std::string::npos && st.estimate > 1000000000000000ull &&
              !fs::exists(base / "wide.ghx") && !fs::exists(base / "wide.ghc"));
        // The formats of before past what they list: refused, nothing written.
        CHECK(!writeChartAsOwnGhc(str(base / "wide.ghc"), wide, err) && err.find(".ghx lists any number") != std::string::npos &&
              !fs::exists(base / "wide.ghc") && !fs::exists(base / "wide.ghc.part"));
    }
    // No cache for a .ghx (2.8.0's GHX integration): a .ghx of 3,000,000
    // records (1,000 notes a lane each millisecond for 0.75 s) is read from
    // the file each time, each record a note of its own - damaged in place
    // (its size and time kept), refused at once.
    {
        MaxNotesSpec sp;
        sp.fromMs = 1000;
        sp.toMs = 1749;
        sp.total = Count(uint64_t(3000000));
        Chart m;
        CHECK(makeMaxNotesChart(sp, m, err) && writeChartAsGhx(str(base / "spam-cells.ghx"), m, err));
        const fs::path dir = base / "cache";
        const std::string was = chartCacheDir();
        setChartCacheDir(str(dir));
        auto cacheFiles = [&] {
            size_t n = 0;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) n += it->path().extension() == ".ghcc";
            return n;
        };
        Chart a;
        CHECK(loadChartFile(str(base / "spam-cells.ghx"), "Normal", a, err) && a.playerNotes == Count(uint64_t(3000000)) &&
              a.notes.size() == 3000000 && !a.compressedSpam && cacheFiles() == 0);
        {
            const fs::path f = base / "spam-cells.ghx";
            const auto when = fs::last_write_time(f);
            std::fstream io(f, std::ios::in | std::ios::out | std::ios::binary);
            io.seekp(std::streamoff(fs::file_size(f) / 2));
            io.put('\x5A');
            io.close();
            fs::last_write_time(f, when);
            std::string sk;
            StreamedNotes direct;
            Chart c;
            CHECK(!readGhxChart(str(f), sk, direct, err) && !loadChartFile(str(f), "Normal", c, err));  // its checksums say no
        }
        // AutoChart's mark comes back with it.
        Chart ac = m;
        ac.autoCharted = true;
        CHECK(writeChartAsGhx(str(base / "ac-cells.ghx"), ac, err));
        Chart ac1;
        CHECK(loadChartFile(str(base / "ac-cells.ghx"), "Normal", ac1, err) && ac1.autoCharted && ac1.playerNotes == a.playerNotes &&
              cacheFiles() == 0);
        setChartCacheDir(was);
    }
}


// Issue #124: past a billion notes (here past a lowered limit) every note is
// listed all the same - notes apart, short runs, long runs (codec 35 blocks:
// a lead, then full blocks, the same frame again and again), holds, notes of
// a type - in revision 3: read by GHX's own reader record by record, and by
// the game run by run (each run one note counting all of it), damage caught,
// the cache keeping the notes that count more than a stack byte.
void testListed(const fs::path& base) {
    std::string err;
    setGhxListedPast(1000);
    Chart mix;
    mix.title = "Mix";
    mix.tempo.push_back({0, 120, 0});
    mix.noteTypes.push_back("Hurt Note");
    for (int k = 0; k < 3000; ++k) {
        Note n;
        n.time = 1000 + 37.5 * k;
        n.lane = uint16_t(k % 4);
        n.side = uint8_t((k / 4) % 2);
        if (k % 7 == 0) n.length = 120;
        if (k % 11 == 0) n.type = 1;
        mix.notes.push_back(n);
        // (After the last long run - long at 8 MiB blocks - notes apart: a
        // block of codec 1 or 4.)
        const uint64_t c = k > 2500 ? 1 : k == 2500 ? 1000000 : k % 97 == 0 ? 150000 : k % 13 == 0 ? 300 : k < 600 ? 4 : 1;
        mix.setCount(mix.notes.back(), Count(c));
    }
    mix.finalize(120);
    const Count total = mix.playerNotes + mix.opponentNotes;
    std::string saved;
    GhxWriteStats st;
    CHECK(writeChartAsOwn(str(base / "mix.ghx"), mix, saved, err, &st) && saved == str(base / "mix.ghx") && st.listed && !st.asGhc &&
          Count(st.notes) == total && st.bytes == fileSize(saved));
    if (!st.listed) std::printf("    mix.ghx: %s\n", err.c_str());
    uint64_t blockEnd = 0;
    {
        ghx::Reader r(base / "mix.ghx");
        unsigned codecs = 0;
        {
            // Each block's codec: the byte after its frame's tag.
            std::ifstream f(base / "mix.ghx", std::ios::binary);
            for (size_t i = 0; i < r.blocks(); ++i) {
                char head[5] = {};
                f.seekg(std::streamoff(r.block_offset(i)));
                f.read(head, 5);
                const unsigned codec = static_cast<unsigned char>(head[4]);
                codecs |= 1u << (codec == 35 ? 5 : codec & 31);
            }
        }
        blockEnd = r.note_region_end();
        CHECK(r.revision() == 3 && Count(r.declared_notes()) == total && r.visit_all(nullptr, UINT64_MAX) == r.declared_notes() &&
              (codecs & 1u << 5) && (codecs & (1u << 1 | 1u << 4)));
    }
    // (Read back within the resident budget: each record a note of its own.)
    auto sameAs = [&](const Chart& b) {
        std::string why;
        const bool same = !b.compressedSpam && sameListed(mix, b, why);
        if (!same) std::printf("    mix.ghx: %s\n", why.c_str());
        return same;
    };
    Chart back;
    CHECK(loadChartFile(saved, "Normal", back, err) && sameAs(back));
    // Written again from what was read: the same file.
    {
        std::string sk;
        StreamedNotes sn;
        std::string again;
        CHECK(readGhxChart(saved, sk, sn, err) && writeOwnChart(str(base / "mix2.ghx"), sk, sn, again, err, &st) &&
              slurp(base / "mix2.ghx") == slurp(base / "mix.ghx"));
    }
    // Damage anywhere is caught: in a block, the last block, a page.
    const std::string good = slurp(base / "mix.ghx");
    for (const uint64_t at : {uint64_t(good.size() / 3), uint64_t(good.size() / 2), blockEnd - 1, blockEnd + 1}) {
        std::string bad = good;
        bad[size_t(at)] = char(bad[size_t(at)] ^ 0x5A);
        put(base / "bad.ghx", bad);
        std::string sk;
        StreamedNotes sn;
        const bool read = readGhxChart(str(base / "bad.ghx"), sk, sn, err);
        if (read) std::printf("    mix.ghx damaged at %llu of %zu: read\n", (unsigned long long)at, good.size());
        CHECK(!read);
    }
    // What will be made, how far a write is, and a stop: no file made, the
    // one there kept as it was.
    {
        std::string sk, out;
        StreamedNotes sn;
        CHECK(readGhxChart(str(base / "mix2.ghx"), sk, sn, err));
        const OwnChartPlan plan = planOwnChart(str(base / "p.ghx"), sn);
        GhxProgress prog;
        setGhxProgress(&prog);
        const bool wrote = writeOwnChart(str(base / "p.ghx"), sk, sn, out, err, &st);
        setGhxProgress(nullptr);
        CHECK(plan.pastBillion && !plan.tooBig && plan.total == total && plan.blockTarget == (8u << 20) && wrote &&
              prog.total.load() == total.sat64() && prog.written.load() == total.sat64() && prog.fraction() == 1.0 &&
              plan.estimate > st.bytes / 2 && plan.estimate < st.bytes * 2);
        if (!(plan.estimate > st.bytes / 2 && plan.estimate < st.bytes * 2))
            std::printf("    estimate %llu for %llu bytes\n", (unsigned long long)plan.estimate, (unsigned long long)st.bytes);
        GhxProgress stop;
        stop.cancel = true;
        setGhxProgress(&stop);
        const std::string before = slurp(base / "p.ghx");
        const bool stopped = !writeOwnChart(str(base / "p.ghx"), sk, sn, out, err, &st) && err == kGhxStopped;
        setGhxProgress(nullptr);
        CHECK(stopped && slurp(base / "p.ghx") == before && !fs::exists(base / "p.ghx.part"));
        Chart small;
        small.tempo.push_back({0, 120, 0});
        small.notes.push_back(Note{});
        small.finalize(120);
        std::string j;
        StreamedNotes one;
        CHECK(chartAsStreamed(small, j, one, err, true) && !planOwnChart(str(base / "q.ghx"), one).pastBillion);
    }
    setGhxListedPast(0);
    CHECK(ghxListedPast() == kGhxMaxNotes);
}

// Charts packed with Zstandard (<chart>.ghx.zst, 2.9.1) read where they
// are, in full, nothing unpacked to the disk: one past the resident budget
// (read run by run) and a small one (GHX's own reader, record by record),
// in frames that never meet a block's edge and in big ones, with and
// without a seek table - the same chart as the .ghx, every note. Damage and
// a file cut short are caught and said; the converter unpacks to a .ghx
// byte for byte and reads it straight into other formats.
// Past 2^64 notes (2.9.1): a .ghx lists any number of them, the count
// kept whole. Its root says the count with every digit, GHX's reader takes
// it, and a chart that holds fewer notes than it says is refused all the
// same. (A .ghx really listing 2^64 notes would take petabytes: here a
// small one says it has them.)
void testPast64(const fs::path& base) {
    std::string err, saved;
    setGhxListedPast(1000);
    Chart c;
    c.title = "Past";
    c.tempo.push_back({0, 120, 0});
    for (int k = 0; k < 40; ++k) {
        Note n;
        n.time = 500 + 25.0 * k;
        n.lane = uint16_t(k % 4);
        c.notes.push_back(n);
        c.setCount(c.notes.back(), Count(uint64_t(k == 7 ? 5000 : 2)));  // 5,078 in all
    }
    c.finalize(120);
    GhxWriteStats st;
    CHECK(writeChartAsOwn(str(base / "past.ghx"), c, saved, err, &st) && st.listed);
    const std::string file = slurp(base / "past.ghx");
    // The footer (GHP3, where the root's envelope is, its size, its SHA-256)
    // and the envelope (1 and the root deflated, or 0 and the root).
    CHECK(file.size() > 52 && file.compare(file.size() - 52, 4, "GHP3") == 0);
    if (file.size() <= 52 || file.compare(file.size() - 52, 4, "GHP3") != 0) return;
    uint64_t at = 0, size = 0, rawLen = 0;
    std::memcpy(&at, file.data() + file.size() - 48, 8);
    std::memcpy(&size, file.data() + file.size() - 40, 8);
    const std::string env = file.substr(size_t(at), size_t(size));
    std::memcpy(&rawLen, env.data() + 1, 8);
    std::string root = env.substr(9);
    if (env[0] == 1) {
        root.assign(size_t(rawLen), '\0');
        mz_ulong m = mz_ulong(rawLen);
        CHECK(mz_uncompress(reinterpret_cast<unsigned char*>(root.data()), &m,
                            reinterpret_cast<const unsigned char*>(env.data() + 9), mz_ulong(env.size() - 9)) == MZ_OK &&
              m == rawLen);
    }
    const std::string was = "\"notes\":5078,";
    CHECK(root.find(was) != std::string::npos);
    if (root.find(was) == std::string::npos) return;
    auto saying = [&](const std::string& count) {  // the file, its root saying `count` notes
        std::string r = root;
        r.replace(r.find(was), was.size(), "\"notes\":" + count + ",");
        std::string e(1, '\0');
        const uint64_t n = r.size();
        e.append(reinterpret_cast<const char*>(&n), 8);
        e += r;
        Sha256 h;
        h.update(e.data(), e.size());
        const auto sha = h.finish();
        std::string out = file.substr(0, size_t(at)) + e + "GHP3";
        const uint64_t es = e.size();
        out.append(reinterpret_cast<const char*>(&at), 8);
        out.append(reinterpret_cast<const char*>(&es), 8);
        out.append(reinterpret_cast<const char*>(sha.data()), 32);
        return out;
    };
    // Its own count, written again: read as before.
    put(base / "past-same.ghx", saying("5078"));
    Chart back;
    CHECK(loadChartFile(str(base / "past-same.ghx"), "Normal", back, err) && back.playerNotes + back.opponentNotes == Count(5078));
    // 2^64 + 5,078: GHX's reader takes every digit...
    const std::string past = "18446744073709556694";
    put(base / "past-said.ghx", saying(past));
    try {
        ghx::Reader r(base / "past-said.ghx");
        CHECK(r.declared_notes() == UINT64_MAX && r.declared_notes_text() == past);
    } catch (const std::exception& e) {
        CHECK(!"GHX's reader takes a count past 2^64");
        std::printf("    %s\n", e.what());
    }
    CHECK(isGhxChart(str(base / "past-said.ghx")) && ghxDeclaredNotes(str(base / "past-said.ghx")) == UINT64_MAX);
    // ...and the game counts every note it lists: 5,078, not what it says.
    CHECK(!loadChartFile(str(base / "past-said.ghx"), "Normal", back, err) &&
          err.find("not the notes it says it has") != std::string::npos);
    // A count of every digit past 10^4096 - 1, or no whole number: not a .ghx.
    for (const std::string& bad : {std::string(4097, '9'), std::string("5078.5"), std::string("1e30"), std::string("-5")}) {
        put(base / "past-bad.ghx", saying(bad));
        CHECK(!isGhxChart(str(base / "past-bad.ghx")) && ghxDeclaredNotes(str(base / "past-bad.ghx")) == 0);
    }
    setGhxListedPast(0);
}

void testPacked(const fs::path& base) {
    std::string err;
    setGhxListedPast(1000);
    Chart big;
    big.title = "Packed";
    big.tempo.push_back({0, 120, 0});
    for (int k = 0; k < 600; ++k) {
        Note n;
        n.time = 500 + 25.0 * k;
        n.lane = uint16_t(k % 4);
        n.side = uint8_t((k / 4) % 2);
        if (k % 9 == 0) n.length = 100;
        big.notes.push_back(n);
        big.setCount(big.notes.back(), Count(uint64_t(k == 300 ? 12000000 : k % 50 == 0 ? 70000 : k < 100 ? 3 : 1)));
    }
    big.finalize(120);
    Chart small;
    small.title = "Small";
    small.tempo.push_back({0, 150, 0});
    for (int k = 0; k < 60; ++k) {
        Note n;
        n.time = 200 + 50.0 * k;
        n.lane = uint16_t((k * 3) % 4);
        n.side = uint8_t(k % 2);
        small.notes.push_back(n);
    }
    small.finalize(150);
    const fs::path z = base / "packed";
    fs::create_directories(z);
    std::string saved;
    GhxWriteStats st;
    CHECK(writeChartAsOwn(str(base / "big.ghx"), big, saved, err, &st) && st.listed);
    CHECK(writeChartAsOwn(str(base / "small.ghx"), small, saved, err, &st));
    const std::string bigPlain = slurp(base / "big.ghx"), smallPlain = slurp(base / "small.ghx");
    // A song list's look at a GHX (Reader::summary): what its reader says,
    // without the page directory read.
    for (const char* name : {"big.ghx", "small.ghx"}) {
        ghx::Reader r(base / name);
        const ghx::Reader::Summary look = ghx::Reader::summary(base / name);
        CHECK(look.revision == r.revision() && look.base_revision == r.base_revision() &&
              look.declared_notes == r.declared_notes() && look.manifest == r.manifest_json());
    }
    // What a song list knows of a file is of the file as it is now: the same
    // size again, a byte of the hash of its manifest wrong, it is no chart;
    // put right, it is again.
    {
        const fs::path f = z / "look.ghx";
        put(f, smallPlain);
        CHECK(isGhxChart(str(f)) && peekChart(str(f)).isChart);
        std::string wrong = smallPlain;
        wrong[wrong.size() - 30] = char(wrong[wrong.size() - 30] ^ 0x55);
        put(f, wrong);
        CHECK(!isGhxChart(str(f)) && !peekChart(str(f)).isChart);
        put(f, smallPlain);
        CHECK(isGhxChart(str(f)) && ghxDeclaredNotes(str(f)) == ghxDeclaredNotes(str(base / "small.ghx")));
        fs::remove(f);
    }
    Chart bigBack, smallBack;
    CHECK(loadChartFile(str(base / "big.ghx"), "Normal", bigBack, err) && loadChartFile(str(base / "small.ghx"), "Normal", smallBack, err));
    CHECK(ghxDeclaredNotes(str(base / "big.ghx")) > 10000000ull);
    auto same = [&](const Chart& a, const Chart& b, const char* what) {
        std::string why;
        const bool ok = sameListed(a, b, why) && a.playerNotes + a.opponentNotes == b.playerNotes + b.opponentNotes;
        if (!ok) std::printf("    %s: %s\n", what, why.c_str());
        return ok;
    };
    struct Case {
        const char* name;
        const std::string* plain;
        const Chart* back;
        size_t frame;
        bool table, sized;
    };
    // (Frames that do not say their size, as zstd writes one from a pipe or
    // with --no-content-size: listed and played all the same, issue #187.)
    const Case cases[] = {{"big-997.ghx.zst", &bigPlain, &bigBack, 997, true, true},
                          {"big-1m.ghx.zst", &bigPlain, &bigBack, 1u << 20, true, true},
                          {"big-plain.ghx.zst", &bigPlain, &bigBack, 4093, false, true},
                          {"big-unsized.ghx.zst", &bigPlain, &bigBack, 65521, false, false},
                          {"small-509.ghx.zst", &smallPlain, &smallBack, 509, true, true},
                          {"small-plain.ghx.zst", &smallPlain, &smallBack, 100000, false, true},
                          {"small-unsized.ghx.zst", &smallPlain, &smallBack, 1u << 22, false, false}};
    for (const Case& c : cases) {
        const fs::path f = z / c.name;
        put(f, zstSeekableRaw(*c.plain, c.frame, c.table, c.sized));
        // Any byte of it, read where it is.
        zst::File zf;
        bool reads = zf.open(str(f), err) && zf.size() == c.plain->size();
        uint64_t seed = 12345;
        for (int i = 0; reads && i < 300; ++i) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            const uint64_t at = (seed >> 11) % c.plain->size();
            const size_t n = size_t(std::min<uint64_t>((seed >> 3) % 5000 + 1, c.plain->size() - at));
            std::string got(n, '\0');
            reads = zf.read(at, got.data(), n, err) && got == c.plain->substr(size_t(at), n);
        }
        std::string past(4, '\0');
        CHECK(reads && !zf.read(c.plain->size() - 2, past.data(), 4, err));
        // A few bytes at a big frame's start, that frame unpacked only as far
        // as they go (the header a song list reads): the same bytes; once a
        // frame for a File, the next look a read; never in a small frame.
        {
            zst::File pf;
            std::string head(8, '\0'), more(8, '\0'), all(c.plain->size(), '\0');
            const bool big = std::min<uint64_t>(c.frame, c.plain->size()) >= (1u << 20);
            CHECK(pf.open(str(f), err) && pf.peekStart(0, head.data(), 8) == big);
            CHECK(!big || head == c.plain->substr(0, 8));
            CHECK(!pf.peekStart(16, more.data(), 8));
            CHECK(pf.read(0, all.data(), all.size(), err) && all == *c.plain);
        }
        if (!reads)
            std::printf("    %s: %s (%llu bytes of %zu)\n", c.name, err.c_str(), (unsigned long long)zf.size(), c.plain->size());
        uint64_t size = 0;
        CHECK(zst::seekableSize(str(f), size, err) == c.table && (!c.table || size == c.plain->size()));
        // The chart, every note: the same as from the .ghx.
        Chart got;
        CHECK(hasGhxExtension(str(f)) && isGhxChart(str(f)) && ghxDeclaredNotes(str(f)) == ghxDeclaredNotes(str(base / (c.plain == &bigPlain ? "big.ghx" : "small.ghx"))));
        const bool loaded = loadChartFile(str(f), "Normal", got, err);
        if (!loaded) std::printf("    %s: %s\n", c.name, err.c_str());
        CHECK(loaded && same(*c.back, got, c.name));
    }
    // Packed by the game (zst::packFile, as every writer of a .ghx.zst):
    // the GHX's manifest and footer a last frame of their own - a song
    // list's look unpacks them alone - and every byte the same.
    {
        const fs::path f = z / "own.ghx.zst";
        CHECK(zst::packFile(str(base / "big.ghx"), str(f), err));
        const std::string packed = slurp(f);
        auto le = [](const std::string& b, size_t at, int n) {
            uint64_t v = 0;
            for (int i = n - 1; i >= 0; --i) v = v << 8 | uint8_t(b[at + size_t(i)]);
            return v;
        };
        const uint64_t manifestLen = le(bigPlain, bigPlain.size() - 52 + 12, 8);
        const uint64_t frames = packed.size() > 21 ? le(packed, packed.size() - 9, 4) : 0;
        CHECK(frames >= 2 && le(packed, packed.size() - 13, 4) == manifestLen + 52);
        zst::File zf;
        std::string all(bigPlain.size(), '\0');
        CHECK(zf.open(str(f), err) && zf.frames() == frames && zf.read(0, all.data(), all.size(), err) && all == bigPlain);
        CHECK(isGhxChart(str(f)) && ghxDeclaredNotes(str(f)) == ghxDeclaredNotes(str(base / "big.ghx")));
        fs::remove(f);
    }
    // Options > GHX notes check (issue #228). First time: a file read before
    // is read again without its notes' hashes, each block found from its
    // own header (across two frames too) instead of the index - the same
    // chart, every note; Never: the same from the start.
    {
        const std::string cacheWas = chartCacheDir();
        const fs::path dir = base / "checked-cache";
        fs::remove_all(dir);
        setChartCacheDir(str(dir));
        for (int mode : {0, 0, 2, 1}) {
            setGhxCheckMode(mode);
            for (const Case& c : cases) {
                Chart got;
                const bool loaded = loadChartFile(str(z / c.name), "Normal", got, err);
                if (!loaded) std::printf("    %s (notes check %d): %s\n", c.name, mode, err.c_str());
                CHECK(loaded && same(*c.back, got, c.name));
            }
        }
        // The big chart's four packings, known by their bytes (the small one is read record by record).
        const std::string list = slurp(dir / "ghx-checked.txt");
        CHECK(std::count(list.begin(), list.end(), '\n') == 4 && list.rfind("sha256 ", 0) == 0);
        // A block's size in its header past the notes' end: refused, unchecked too.
        setGhxCheckMode(2);
        std::string bad = bigPlain;
        const size_t blk = bad.find("BLK1");
        CHECK(blk != std::string::npos);
        if (blk != std::string::npos) {
            const uint32_t huge = 0x7FFFFFF0u;
            std::memcpy(bad.data() + blk + 16, &huge, 4);
            put(z / "bad-size.ghx.zst", zstSeekableRaw(bad, 4093, true, true));
            Chart got;
            CHECK(!loadChartFile(str(z / "bad-size.ghx.zst"), "Normal", got, err) && !err.empty());
            fs::remove(z / "bad-size.ghx.zst");
        }
        setGhxCheckMode(0);
        setChartCacheDir(cacheWas);
        fs::remove_all(dir);
    }
    // Nothing unpacked beside them.
    size_t files = 0;
    for (const auto& e : fs::directory_iterator(z)) files += e.is_regular_file() && zst::isPackedChart(str(e.path().filename()));
    CHECK(files == std::size(cases) && std::distance(fs::directory_iterator(z), fs::directory_iterator()) == std::ptrdiff_t(std::size(cases)));
    // The converter: to a .ghx, unpacked byte for byte; to JSON, read as it is.
    CHECK(convertChartFile(str(z / "big-997.ghx.zst"), str(base / "big-unpacked.ghx")) == 0 && slurp(base / "big-unpacked.ghx") == bigPlain);
    CHECK(convertChartFile(str(z / "small-509.ghx.zst"), str(base / "small-from-zst.json")) == 0 &&
          convertChartFile(str(base / "small.ghx"), str(base / "small-from-ghx.json")) == 0 &&
          slurp(base / "small-from-zst.json") == slurp(base / "small-from-ghx.json") && !fs::exists(z / "small-509.ghx"));
    // Damage: a frame that does not decode (a block of a kind zstd does not
    // know), and a byte changed in what a frame holds (GHX's checksums).
    for (const char* which : {"big", "small"}) {
        const std::string& plain = std::string(which) == "big" ? bigPlain : smallPlain;
        const size_t frame = std::string(which) == "big" ? 997 : 509;
        const std::string good = zstSeekableRaw(plain, frame);
        const size_t each = 13 + 3 + frame, k = (plain.size() / frame) / 2;
        std::string bad = good;
        bad[k * each + 13] = char(bad[k * each + 13] | 0x06);
        put(z / "bad.ghx.zst", bad);
        Chart c;
        const bool read = loadChartFile(str(z / "bad.ghx.zst"), "Normal", c, err);
        CHECK(!read && err.find("damaged") != std::string::npos);
        if (read || err.find("damaged") == std::string::npos) std::printf("    %s, a frame damaged: %s\n", which, read ? "read" : err.c_str());
        bad = good;
        bad[k * each + 16 + frame / 2] = char(bad[k * each + 16 + frame / 2] ^ 0x5A);
        put(z / "bad.ghx.zst", bad);
        CHECK(!loadChartFile(str(z / "bad.ghx.zst"), "Normal", c, err));
        // Cut short: neither a seek table nor whole frames.
        put(z / "bad.ghx.zst", good.substr(0, good.size() - 7));
        CHECK(!loadChartFile(str(z / "bad.ghx.zst"), "Normal", c, err) && !err.empty());
        fs::remove(z / "bad.ghx.zst");
    }
    // Not Zstandard at all, named so.
    put(z / "fake.ghx.zst", smallPlain);
    {
        zst::File zf;
        CHECK(!zf.open(str(z / "fake.ghx.zst"), err) && !isGhxChart(str(z / "fake.ghx.zst")));
    }
    setGhxListedPast(0);
}

// Charts written packed with Zstandard (2.9.1: .ghx.zst is one of the
// formats the game writes): zst::Packer makes what stream_zip.py --zst does
// (frames of 64 MiB, each with its size and checksum, then the seek table),
// a pipe packs what a writer writes start to end, and every writer of a .ghx
// writes one - the library's (written and checked beside it, then packed)
// and the listed one (packed as it is written, never whole on the disk) -
// the same chart as the .ghx, every note. A stop stops it, nothing kept.
// zst::File::repeatEnd (a long run's blocks gone past at once, 3.0.4): how
// far a frame's bytes are the ones `period` before them - found as each frame
// is unpacked (findRepeats: a GHX block's header, the same block after it) or
// compared there - the same as comparing byte by byte, in frames that cut
// the runs anywhere; nothing claimed across a frame's start.
void testRepeatEnd(const fs::path& base) {
    std::mt19937 rng(228);
    auto bytes = [&](size_t n) {
        std::string s(n, '\0');
        for (char& c : s) c = char(rng());
        return s;
    };
    auto block = [&](uint32_t payload) {  // "BLK1", a header of 52 bytes (the payload's size 16 in), the payload
        std::string b = "BLK1" + bytes(12);
        for (int i = 0; i < 4; ++i) b += char((payload >> (8 * i)) & 0xFF);
        return b + bytes(52 - 20) + bytes(payload);
    };
    const std::string a = block(4044), b = block(1000);  // periods 4096 and 1052
    std::string raw = bytes(777);
    for (int i = 0; i < 300; ++i) raw += a;
    std::string changed = a;
    changed[2000] = char(changed[2000] ^ 1);  // the run ends inside a block
    raw += changed + bytes(5000);
    const uint64_t second = raw.size();
    for (int i = 0; i < 120; ++i) raw += b;
    raw += bytes(3000);
    const size_t frame = 200000;
    put(base / "repeats.zst", zstSeekableRaw(raw, frame));
    std::vector<std::pair<uint64_t, uint32_t>> asks;
    for (uint64_t i = 0; i <= 301; ++i) asks.push_back({777 + i * 4096, 4096});
    for (uint64_t i = 0; i <= 120; ++i) asks.push_back({second + i * 1052, 1052});
    for (int i = 0; i < 2000; ++i) asks.push_back({rng() % raw.size(), (rng() & 1) ? 4096u : 1052u});
    for (const bool repeats : {false, true})
        for (const bool knownRight : {false, true}) {
            zst::File f;
            std::string err;
            CHECK(f.open(str(base / "repeats.zst"), err));
            f.readAs(knownRight, repeats);
            int wrong = 0, runs = 0;
            for (const auto& [at, period] : asks) {
                const char* data = nullptr;
                size_t len = 0;
                const uint64_t start = at / frame * frame, end = std::min<uint64_t>(start + frame, raw.size());
                if (!f.view(at, data, len, err) || at + len != end || std::memcmp(data, raw.data() + at, len) != 0) {
                    ++wrong;
                    continue;
                }
                uint64_t to = 0;
                const bool got = f.repeatEnd(at, period, to);
                if (at - start < period) {  // what it is compared with is in the frame before
                    wrong += got;
                    continue;
                }
                uint64_t same = at;
                while (same < end && raw[size_t(same)] == raw[size_t(same - period)]) ++same;
                if ((same - at >= period && !got) || (got && to != same)) ++wrong;
                runs += same - at >= period;
            }
            CHECK(wrong == 0 && runs > 300);
            if (wrong) std::printf("    repeatEnd (repeats %d, known right %d): %d wrong\n", repeats, knownRight, wrong);
        }
}

void testPackedWrite(const fs::path& base) {
    std::string err;
    const fs::path z = base / "packed-write";
    fs::create_directories(z);
    // Bytes in, the same bytes out: one frame, and two (64 MiB and a bit).
    auto byteAt = [](uint64_t i) { return char(uint8_t((i / 7) * 31 + (i % 7) + (i >> 20))); };
    for (const uint64_t n : {uint64_t(0), uint64_t(1), uint64_t(3000001), (uint64_t(64) << 20) + 1000}) {
        const std::string out = str(z / ("bytes-" + std::to_string(n) + ".zst"));
        put(fs::path(std::u8string(out.begin(), out.end())), "an old file of this name");
        zst::Packer pk;
        bool ok = pk.open(out, err);
        std::string chunk;
        for (uint64_t at = 0; ok && at < n;) {
            const uint64_t k = std::min<uint64_t>(n - at, 1000003);
            chunk.resize(size_t(k));
            for (uint64_t i = 0; i < k; ++i) chunk[size_t(i)] = byteAt(at + i);
            ok = pk.write(chunk.data(), chunk.size());
            at += k;
        }
        ok = ok && pk.bytesIn() == n && pk.finish(err);
        CHECK(ok && !fs::exists(out + ".part"));
        if (!ok) std::printf("    packing %llu bytes: %s\n", (unsigned long long)n, err.c_str());
        uint64_t size = 0;
        CHECK(zst::seekableSize(out, size, err) && size == n);
        const std::string packed = slurp(out);
        // Its first frame says its size and has a checksum (as zstandard's
        // ZstdCompressor(write_checksum=True) makes them), the last bytes the
        // seek table's magic, as many frames as 64 MiB go into it.
        const uint32_t frames = n ? uint32_t((n + (uint64_t(64) << 20) - 1) >> 26) : 0;
        CHECK(packed.size() >= 9 && packed.compare(packed.size() - 4, 4, "\xB1\xEA\x92\x8F", 4) == 0 &&
              uint32_t(uint8_t(packed[packed.size() - 9])) == (frames & 0xFF) && packed[packed.size() - 5] == 0);
        // (Its size: Frame_Content_Size_flag, or a single segment's one byte.)
        if (n) CHECK(packed.compare(0, 4, "\x28\xB5\x2F\xFD", 4) == 0 && (uint8_t(packed[4]) & 0x04) && (uint8_t(packed[4]) & 0xE0) != 0);
        zst::File zf;
        CHECK(zf.open(out, err) && zf.size() == n && zf.frames() == frames);
        uint64_t seed = 99;
        bool reads = zf.isOpen();
        for (int i = 0; reads && n && i < 200; ++i) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            // Across the frames' edge too.
            const uint64_t at = i == 0 && n > (uint64_t(64) << 20) ? (uint64_t(64) << 20) - 300 : (seed >> 11) % n;
            const size_t len = size_t(std::min<uint64_t>((seed >> 5) % 4000 + 1, n - at));
            std::string got(len, '\0');
            reads = zf.read(at, got.data(), len, err);
            for (size_t k = 0; reads && k < len; ++k) reads = got[k] == byteAt(at + k);
        }
        CHECK(reads);
        if (n < 10000000) {
            const std::string back = str(z / "bytes.back");
            bool same = zst::unpack(out, back, err);
            const std::string b = slurp(fs::path(std::u8string(back.begin(), back.end())));
            same = same && b.size() == n;
            for (size_t k = 0; same && k < b.size(); ++k) same = b[k] == byteAt(k);
            CHECK(same);
            fs::remove(fs::path(std::u8string(back.begin(), back.end())));
        }
        fs::remove(fs::path(std::u8string(out.begin(), out.end())));
    }
    // Not finished: nothing kept, the file there as it was.
    {
        put(z / "kept.zst", "as it was");
        {
            zst::Packer pk;
            CHECK(pk.open(str(z / "kept.zst"), err) && pk.write("abc", 3));
        }
        CHECK(slurp(z / "kept.zst") == "as it was" && !fs::exists(z / "kept.zst.part"));
        fs::remove(z / "kept.zst");
        zst::Packer pk;
        CHECK(!pk.open(str(z / "no such folder" / "x.zst"), err) && !err.empty());
    }
    // Through a pipe: what a FILE* is written, packed.
    {
        zst::PackPipe pipe;
        FILE* w = pipe.open(str(z / "piped.zst"), err);
        CHECK(w != nullptr);
        std::string all;
        for (int k = 0; w && k < 20000; ++k) {
            const std::string line = "{\"t\":" + std::to_string(k * 37) + ",\"lane\":" + std::to_string(k % 4) + "}\n";
            all += line;
            std::fwrite(line.data(), 1, line.size(), w);
        }
        if (w) std::fclose(w);
        CHECK(w && pipe.finish(err) && !fs::exists(z / "piped.zst.part"));
        zst::File zf;
        std::string got(all.size(), '\0');
        CHECK(zf.open(str(z / "piped.zst"), err) && zf.size() == all.size() && zf.read(0, got.data(), got.size(), err) && got == all);
        // Given up on: nothing made.
        zst::PackPipe gone;
        FILE* g = gone.open(str(z / "gone.zst"), err);
        CHECK(g != nullptr);
        if (g) {
            std::fwrite(all.data(), 1, 1000, g);
            std::fclose(g);
        }
        CHECK(gone.abort().empty() && !fs::exists(z / "gone.zst") && !fs::exists(z / "gone.zst.part"));
    }
    // The game's writers: a chart saved as x.ghx.zst is the chart saved as
    // x.ghx, packed - by the library's writer and by the listed one.
    setGhxListedPast(1000);
    Chart small, big;
    small.title = "Small packed";
    small.tempo.push_back({0, 140, 0});
    for (int k = 0; k < 80; ++k) {
        Note n;
        n.time = 300 + 40.0 * k;
        n.lane = uint16_t((k * 5) % 4);
        n.side = uint8_t(k % 2);
        if (k % 6 == 0) n.length = 80;
        small.notes.push_back(n);
    }
    small.finalize(140);
    big.title = "Big packed";
    big.tempo.push_back({0, 120, 0});
    for (int k = 0; k < 500; ++k) {
        Note n;
        n.time = 500 + 25.0 * k;
        n.lane = uint16_t(k % 4);
        n.side = uint8_t((k / 4) % 2);
        big.notes.push_back(n);
        big.setCount(big.notes.back(), Count(uint64_t(k == 200 ? 9000000 : k % 40 == 0 ? 50000 : 2)));
    }
    big.finalize(120);
    CHECK(isWritableGhxName("x.ghx.zst") && isWritableGhxName("X.GHX.ZST") && !isWritableGhxName("x.json.zst"));
    auto same = [&](const Chart& a, const Chart& b, const char* what) {
        std::string why;
        const bool ok = sameListed(a, b, why) && a.playerNotes + a.opponentNotes == b.playerNotes + b.opponentNotes;
        if (!ok) std::printf("    %s: %s\n", what, why.c_str());
        return ok;
    };
    for (const Chart* c : {&small, &big}) {
        const std::string name = c == &small ? "small" : "big";
        std::string saved;
        GhxWriteStats plainSt, packedSt;
        CHECK(writeChartAsOwn(str(z / (name + ".ghx")), *c, saved, err, &plainSt));
        const bool wrote = writeChartAsOwn(str(z / (name + ".ghx.zst")), *c, saved, err, &packedSt);
        if (!wrote) std::printf("    %s.ghx.zst: %s\n", name.c_str(), err.c_str());
        CHECK(wrote && saved == str(z / (name + ".ghx.zst")) && packedSt.listed == plainSt.listed && packedSt.notes == plainSt.notes &&
              packedSt.bytes == fileSize(saved) && (c == &big) == packedSt.listed);
        Chart fromPlain, fromPacked;
        CHECK(loadChartFile(str(z / (name + ".ghx")), "Normal", fromPlain, err) && same(*c, fromPlain, (name + ".ghx").c_str()));
        const bool loaded = loadChartFile(str(z / (name + ".ghx.zst")), "Normal", fromPacked, err);
        if (!loaded) std::printf("    %s.ghx.zst read: %s\n", name.c_str(), err.c_str());
        CHECK(loaded && same(*c, fromPacked, (name + ".ghx.zst").c_str()) &&
              ghxDeclaredNotes(str(z / (name + ".ghx.zst"))) == ghxDeclaredNotes(str(z / (name + ".ghx"))));
        // Saved again over it: replaced, nothing left beside it.
        CHECK(writeChartAsOwn(str(z / (name + ".ghx.zst")), *c, saved, err, &packedSt));
        // The converter: a .ghx into a .ghx.zst is its bytes packed as they are.
        ChartConvertInfo info;
        CHECK(convertChart(str(z / (name + ".ghx")), str(z / (name + "-conv.ghx.zst")), err, &info) &&
              info.notes == Count(ghxDeclaredNotes(str(z / (name + ".ghx")))));
        CHECK(zst::unpack(str(z / (name + "-conv.ghx.zst")), str(z / (name + "-conv.ghx")), err) &&
              slurp(z / (name + "-conv.ghx")) == slurp(z / (name + ".ghx")));
        fs::remove(z / (name + "-conv.ghx"));
        CHECK(convertChartFile(str(z / (name + ".ghx")), str(z / (name + "-cli.ghx.zst"))) == 0 &&
              zst::unpack(str(z / (name + "-cli.ghx.zst")), str(z / (name + "-cli.ghx")), err) &&
              slurp(z / (name + "-cli.ghx")) == slurp(z / (name + ".ghx")));
        fs::remove(z / (name + "-cli.ghx"));
    }
    // From a JSON (GHX's explicit import, then packed), and from a .ghx.zst.
    CHECK(convertChartFile(str(z / "small.ghx"), str(z / "small.json")) == 0);
    {
        ChartConvertInfo info;
        Chart back;
        const bool ok = convertChart(str(z / "small.json"), str(z / "small-json.ghx.zst"), err, &info) &&
                        loadChartFile(str(z / "small-json.ghx.zst"), "Normal", back, err);
        if (!ok) std::printf("    small.json -> .ghx.zst: %s\n", err.c_str());
        CHECK(ok && same(small, back, "small-json.ghx.zst"));
        Chart again;
        CHECK(convertChartFile(str(z / "big.ghx.zst"), str(z / "big-again.ghx.zst")) == 0 &&
              loadChartFile(str(z / "big-again.ghx.zst"), "Normal", again, err) && same(big, again, "big-again.ghx.zst"));
    }
    // A stop: nothing written, nothing left (the library's writer and the listed one).
    for (const Chart* c : {&small, &big}) {
        GhxProgress gp;
        gp.cancel = true;
        setGhxProgress(&gp);
        std::string saved;
        const std::string out = str(z / (c == &small ? "stopped-small.ghx.zst" : "stopped-big.ghx.zst"));
        const bool wrote = writeChartAsOwn(out, *c, saved, err);
        setGhxProgress(nullptr);
        CHECK(!wrote && err == kGhxStopped);
        if (wrote || err != kGhxStopped) std::printf("    stopped: %s\n", wrote ? "written" : err.c_str());
    }
    // Nothing beside what was saved: no .part, no .ghx it was packed from.
    for (const auto& e : fs::directory_iterator(z)) {
        const std::string n = str(e.path().filename());
        const bool expected = n == "piped.zst" || n == "small.json" || endsWithI(n, ".ghx") ||
                              (zst::isPackedChart(n) && n.rfind("stopped", 0) != 0);
        CHECK(expected);
        if (!expected) std::printf("    left over: %s\n", n.c_str());
    }
    setGhxListedPast(0);
}

// ------------------------------------------------ the split layout ----
// 3.0.5 (ghx_split.hpp): the chart in files of its own inside the .ghx - the
// notes alone, each a bit (version 1, the notes as a matrix of 0s and 1s)
// or a record (version 2) of its own, and the song's, background's,
// sections', events' and note types' files beside them. Packed with the
// engine's own context mixing (version 3), with Zstandard or not at all;
// unpacked, every note's bit or record.

using SplitKey = std::tuple<uint64_t, int, uint32_t, std::string, bool>;  // time's bits, lane, hold's bits, type, alt
// Each array's notes however they are stacked or ordered: how many of each.
std::vector<std::map<SplitKey, Count>> splitNotesOf(const StreamedNotes& sn) {
    std::vector<std::map<SplitKey, Count>> out;
    for (size_t a = 0; a + 1 < sn.rangeStart.size(); ++a) {
        auto& m = out.emplace_back();
        for (size_t i = sn.rangeStart[a]; i < sn.rangeStart[a + 1]; ++i) {
            const StreamedNote& n = sn.notes[i];
            const Count c = sn.countAt(i);
            if (c.isZero()) continue;
            uint64_t tb;
            std::memcpy(&tb, &n.time, 8);
            const float len = n.length == 0 ? 0.0f : n.length;
            uint32_t lb;
            std::memcpy(&lb, &len, 4);
            m[{tb, n.noteData(), lb, n.typeIdx() ? sn.types.at(n.typeIdx() - 1) : std::string(), n.alt()}] += c;
        }
    }
    return out;
}

std::string splitPsychJson() {
    std::string j =
        "{\"song\":{\"song\":\"Split Song\",\"bpm\":150,\"speed\":2.4,\"needsVoices\":true,\"player1\":\"bf\",\"player2\":\"dad\","
        "\"gfVersion\":\"gf\",\"stage\":\"spooky\",\"events\":[[1000,[[\"Hey!\",\"BF\",\"0.6\"]]],[2500,[[\"Change Scroll Speed\",\"1.5\",\"1\"]]]],"
        "\"notes\":[";
    for (int s = 0; s < 5; ++s) {
        j += std::string(s ? "," : "") + "{\"mustHitSection\":" + (s % 2 ? "true" : "false") + ",\"lengthInSteps\":16,\"sectionNotes\":[";
        bool first = true;
        auto add = [&](const std::string& n) {
            j += (first ? "" : ",") + n;
            first = false;
        };
        const int t0 = s * 1600;
        if (s == 1)
            for (int k = 0; k < 700; ++k) add("[" + std::to_string(t0) + ",3,0]");  // a stack of 700
        if (s == 2) {
            add("[" + std::to_string(t0) + ",1,0,true]");  // an alt note
            add("[" + std::to_string(t0 + 4) + ",2,0,\"Hurt Note\"]");
            add("[" + std::to_string(t0 + 9) + ",-1,\"Hey!\",\"GF\",\"0.4\"]");  // an old event among the notes
        }
        if (s == 3) {
            add("[" + std::to_string(t0) + ",0,0]");  // both sides at once
            add("[" + std::to_string(t0) + ",4,0]");
        }
        for (int k = 0; k < 64; ++k)
            add("[" + std::to_string(t0 + 25 + k * 12) + "." + std::to_string(k % 10) + "," + std::to_string(k % 8) + "," +
                (k % 6 == 0 ? "187.5" : "0") + (k % 11 == 0 ? ",\"GF Sing\"" : "") + "]");
        j += "]}";
    }
    j += "]},\"generatedBy\":\"gh_tests\",\"extra\":{\"a\":[1,2,3]}}";
    return j;
}

// One array of notes as the game holds them, and a chart with one section around it.
const char* kSplitOneSection = "{\"song\":{\"song\":\"Made\",\"bpm\":120,\"speed\":2,\"player1\":\"bf\",\"player2\":\"dad\","
                               "\"notes\":[{\"mustHitSection\":true,\"sectionNotes\":[{\"__gh_stream\":0}]}]}}";

// A split .ghx written with nothing packed (GHX compression > None), its
// notes.bin read here on its own, frame by frame as it lies in the file
// ("GXF1", the codec, the kind of frame, the payload's size; notes 4: each
// note's record, varint(kind * 2 + next)): how many records, how many at a
// time after the one before, the most kinds a time's notes have.
struct SplitRecords {
    uint64_t records = 0, times = 0;
    bool ok = true;
};
SplitRecords splitRecordsOf(const std::string& file) {
    SplitRecords r;
    const auto u64 = [&](size_t at) {
        uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = v << 8 | static_cast<unsigned char>(file[at + i]);
        return v;
    };
    size_t at = 16;  // the file's header
    while (at + 24 <= file.size() && file.compare(at, 4, "GXF1") == 0) {
        const unsigned codec = static_cast<unsigned char>(file[at + 4]), kind = static_cast<unsigned char>(file[at + 5]);
        const size_t head = kind == 0 ? 24 : 64;
        const uint64_t payload = u64(at + 8);
        if (at + head + payload + 32 > file.size()) return SplitRecords{0, 0, false};
        if (kind == 4) {
            if (codec != 0) r.ok = false;  // packed: not this test's
            uint64_t v = 0;
            int sh = 0;
            for (uint64_t i = 0; i < payload; ++i) {
                const unsigned c = static_cast<unsigned char>(file[at + head + i]);
                v |= uint64_t(c & 0x7F) << sh;
                sh += 7;
                if (c & 0x80) continue;
                ++r.records;
                r.times += v & 1;
                v = 0;
                sh = 0;
            }
            if (sh) r.ok = false;  // a record cut in two
        }
        at += head + payload + 32;
    }
    if (file.compare(at, 4, "DIR1") != 0) r.ok = false;
    return r;
}

// The same for its notes as bits (GHX notes > Bits; notes 1, 2 and 3):
// each note a 1 of its own in a bitmap or unary frame, after the kinds of
// note the frame walks (its run frames: 0xFF again and again, a 1 a note),
// and in a list frame each note its kind named (a varint; 1, the same kind
// again) and a 0 to end a time. How many notes so, and how many the frames
// say they hold.
struct SplitBits {
    uint64_t notes = 0, said = 0, frames = 0;
    bool ok = true;
};
SplitBits splitBitsOf(const std::string& file) {
    SplitBits r;
    const auto get = [&](size_t at, int n) {
        uint64_t v = 0;
        for (int i = n - 1; i >= 0; --i) v = v << 8 | static_cast<unsigned char>(file[at + i]);
        return v;
    };
    size_t at = 16;  // the file's header
    while (at + 24 <= file.size() && file.compare(at, 4, "GXF1") == 0) {
        const unsigned codec = static_cast<unsigned char>(file[at + 4]), kind = static_cast<unsigned char>(file[at + 5]);
        const size_t head = kind == 0 ? 24 : 64;
        const uint64_t payload = get(at + 8, 8);
        if (at + head + payload + 32 > file.size()) return SplitBits{0, 0, 0, false};
        if (kind >= 1 && kind <= 3) {
            if (codec != 0) r.ok = false;  // packed: not this test's
            ++r.frames;
            r.said += get(at + 32, 8);
            const auto* b = reinterpret_cast<const unsigned char*>(file.data() + at + head);
            if (kind == 3) {
                uint64_t v = 0;
                int sh = 0;
                for (uint64_t i = 0; i < payload; ++i) {
                    v |= uint64_t(b[i] & 0x7F) << sh;
                    sh += 7;
                    if (b[i] & 0x80) continue;
                    r.notes += v != 0;
                    v = 0;
                    sh = 0;
                }
                if (sh) r.ok = false;  // a kind cut in two
            } else {
                const uint64_t kinds = get(at + 52, 4);
                if (kinds > payload) r.ok = false;
                for (uint64_t i = kinds; i < payload; ++i)
                    for (unsigned c = b[i]; c; c &= c - 1) ++r.notes;
            }
        }
        at += head + payload + 32;
    }
    if (file.compare(at, 4, "DIR1") != 0) r.ok = false;
    return r;
}

// What every way of packing a split .ghx does the same: written, read back
// and played, each note one of its own.
void testSplitWith(const fs::path& d, GhxSplitCodec codec, GhxSplitNotes form) {
    fs::create_directories(d);
    setGhxSplitCodec(codec);
    setGhxSplitNotes(form);
    const bool cm = codec == GhxSplitCodec::Max, stored = codec == GhxSplitCodec::None;
    const bool bits = !cm && form == GhxSplitNotes::Bits;  // Maximum: the same file for either form
    const unsigned version = cm ? 4 : bits ? 1 : 2;
    const std::string label = cm ? std::string("Maximum") : std::string(stored ? "None" : "Zstandard") + (bits ? ", bits" : ", records");
    const char* name = label.c_str();
    std::string err, why, saved;
    // A chart with all there is: holds, types, alt notes, a stack, an old
    // event among the notes, both sides at once, the background's names,
    // the song's events and the chart's own keys.
    put(d / "song.json", splitPsychJson());
    std::string sj;
    StreamedNotes nj;
    CHECK(streamChartSkeleton(str(d / "song.json"), sj, nj, err));
    const uint64_t expected = 5 * 64 + 700 + 2 + 2;
    GhxWriteStats st;
    const bool wrote = writeOwnChart(str(d / "song.ghx"), sj, nj, saved, err, &st);
    if (!wrote) std::printf("    split song.ghx: %s\n", err.c_str());
    CHECK(wrote && saved == str(d / "song.ghx") && st.total == Count(expected) && st.notes == expected && !st.listed);
    CHECK(isSplitGhxFile(str(d / "song.ghx")) && isGhxChart(str(d / "song.ghx")) && ghxDeclaredNotes(str(d / "song.ghx")) == expected);
    CHECK(!fs::exists(d / "song.ghx.part"));
    if (stored) {  // unpacked: each note its own 1, or its own record
        const SplitBits bt = splitBitsOf(slurp(d / "song.ghx"));
        const SplitRecords rc = splitRecordsOf(slurp(d / "song.ghx"));
        CHECK(bits ? bt.ok && bt.frames > 0 && bt.notes == expected && bt.said == expected && rc.records == 0
                   : rc.ok && rc.records == expected && bt.frames == 0);
    }
    {
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "song.ghx"), info, err) && info.notes == Count(expected) && info.version == version);
        std::vector<std::string> names;
        for (const auto& p : info.parts) names.push_back(p.name);
        if (cm) {
            CHECK(names == std::vector<std::string>{"stream"});
        } else {
            CHECK(info.arrays == 5);
            CHECK((names == std::vector<std::string>{"song.json", "stage.json", "sections.json", "events.json", "chart.json", "types.json",
                                                     "channels.bin", "rows.bin", "notes.bin"}));
            for (const auto& p : info.parts)  // a record for each note: a byte each here
                if (p.name == "notes.bin") CHECK(bits ? p.raw > 0 : p.raw == expected);
        }
        CHECK(info.stage.find("\"player2\":\"dad\"") != std::string::npos && info.stage.find("\"stage\":\"spooky\"") != std::string::npos &&
              info.song.find("\"player2\"") == std::string::npos && info.song.find("\"song\":\"Split Song\"") != std::string::npos);
    }
    const ChartPeek pk = peekGhxChart(str(d / "song.ghx"));
    CHECK(pk.isChart && pk.song == "Split Song" && pk.player2 == "dad" && pk.stage == "spooky");
    // Every note back, each one of its own.
    {
        std::string sk;
        StreamedNotes ns;
        bool listed = true, ac = true;
        CHECK(readGhxChart(str(d / "song.ghx"), sk, ns, err, &ac, &listed) && !listed && !ac && ns.preserveIndividualNotes);
        CHECK(splitNotesOf(ns) == splitNotesOf(nj) && ns.notes.size() == expected && streamedTotal(ns) == Count(expected));
        for (size_t i = 0; i < ns.notes.size(); ++i) CHECK(ns.countAt(i) == Count(1));
        // Written again from what was read: the same bytes.
        CHECK(writeOwnChart(str(d / "song2.ghx"), sk, ns, saved, err) && slurp(d / "song2.ghx") == slurp(d / "song.ghx"));
    }
    // The chart as played: the same as from its JSON.
    {
        Chart a, b;
        StreamedNotes ng = nj;
        ng.preserveIndividualNotes = true;  // (as a .ghx plays them)
        CHECK(parseChartStreamed(sj, ng, "Normal", a, err) && loadChartFile(str(d / "song.ghx"), "Normal", b, err));
        const bool same = sameListed(a, b, why);
        if (!same) std::printf("    split song.ghx: %s\n", why.c_str());
        CHECK(same);
        CHECK(b.title == "Split Song" && b.opponent == "dad" && b.stage == "spooky" && b.events.size() == a.events.size() &&
              a.events.size() >= 3);
    }
    // Its JSON without the notes (for what reads a chart's fields).
    {
        std::string j;
        json::Document doc;
        CHECK(readGhxChartJson(str(d / "song.ghx"), j) && doc.parse(j) && j.find("__gh_stream") == std::string::npos &&
              j.find("\"generatedBy\":\"gh_tests\"") != std::string::npos && j.find("\"Hey!\",\"GF\"") != std::string::npos);
    }
    // Psych 1.0's layout (no "song" around the chart) plays the same.
    put(d / "root.json",
        "{\"song\":\"Root\",\"bpm\":120,\"speed\":2,\"format\":\"psych_v1\",\"player1\":\"bf\",\"player2\":\"dad\",\"events\":[[500,[[\"Hey!\",\"\",\"\"]]]],"
        "\"notes\":[{\"mustHitSection\":true,\"sectionNotes\":[[0,0,0],[250,5,100,\"Hurt Note\"]]},{\"mustHitSection\":false,\"sectionNotes\":[[2000,1,0]]}]}");
    {
        Chart r1, r2;
        std::string sr;
        StreamedNotes nr;
        CHECK(convertChartFile(str(d / "root.json"), str(d / "root.ghx")) == 0 && isSplitGhxFile(str(d / "root.ghx")) &&
              streamChartSkeleton(str(d / "root.json"), sr, nr, err));
        nr.preserveIndividualNotes = true;
        CHECK(parseChartStreamed(sr, nr, "Normal", r1, err) && loadChartFile(str(d / "root.ghx"), "Normal", r2, err) &&
              sameChart(r1, r2, why) && r2.notes.size() == 3 && r2.notes[1].length == 100.0f);
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "root.ghx"), info, err));
        bool chartPart = false;
        for (const auto& p : info.parts) chartPart = chartPart || p.name == "chart.json";
        CHECK(!chartPart);
    }
    // Times and holds to the bit: -0 and 0 apart, a time past a million
    // years, one before the song, an endless hold, a hold too short for a
    // float's normal numbers, a hold of less than nothing.
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        const double times[] = {-0.0, 0.0, 0.1 + 0.2, 1e-300, 4.2e16, -250.125, 1234.567890123456789, 1e308};
        for (size_t i = 0; i < std::size(times); ++i) b.addCount(times[i], int(i % 8), 0, "", Count(1), i == 3);
        b.finish();
        sn.notes[0].length = std::numeric_limits<float>::infinity();
        sn.notes[1].length = 1e-40f;
        sn.notes[2].length = -1.5f;
        sn.notes[5].length = 0.1f;
        CHECK(writeSplitGhx(str(d / "bits.ghx"), kSplitOneSection, sn, err, nullptr));
        std::string sk;
        StreamedNotes back;
        CHECK(readSplitGhx(str(d / "bits.ghx"), sk, back, err, nullptr, nullptr, 100, 100) && splitNotesOf(back) == splitNotesOf(sn));
        bool zeroFirst = false;
        for (const StreamedNote& n : back.notes)
            if (n.time == 0) {
                zeroFirst = std::signbit(n.time);  // -0 comes before 0
                break;
            }
        CHECK(zeroFirst && back.notes.size() == std::size(times));
        // A time that is no number, or a hold that is no number: not written.
        StreamedNotes nan = sn;
        nan.notes[4].length = std::numeric_limits<float>::quiet_NaN();
        CHECK(!writeSplitGhx(str(d / "nan.ghx"), kSplitOneSection, nan, err, nullptr) && !fs::exists(d / "nan.ghx"));
    }
    // A grid full of notes: a bit or a record each.
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        for (int r = 0; r < 100000; ++r)
            for (int lane = 0; lane < 8; ++lane) b.addCount(r * 10.0, lane, 0, "", Count(1), false);
        b.finish();
        CHECK(writeSplitGhx(str(d / "grid.ghx"), kSplitOneSection, sn, err, nullptr));
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "grid.ghx"), info, err) && info.notes == Count(800000));
        if (!cm) {
            CHECK(info.rows == 100000 && info.channels == 8);
            // 800,000 records, a byte each; or 800,000 bits, one bitmap frame
            // (100,000 rows by its 8 kinds of note, the 8 named first: 9 bytes).
            for (const auto& p : info.parts)
                if (p.name == "notes.bin") CHECK(p.raw == (bits ? 800000u / 8 + 9 : 800000u));
        }
        CHECK(fs::file_size(d / "grid.ghx") < (cm ? 1000u : stored ? 1000000u : 20000u));  // None: notes.bin and rows.bin as they are
        if (stored && bits) CHECK(splitBitsOf(slurp(d / "grid.ghx")).notes == 800000);
        std::printf("split (%s): 800,000 notes on a full grid, %s bytes; song.ghx %s bytes\n", name,
                    Count(uint64_t(fs::file_size(d / "grid.ghx"))).grouped().c_str(), Count(uint64_t(fs::file_size(d / "song.ghx"))).grouped().c_str());
        std::string sk;
        StreamedNotes back;
        CHECK(readSplitGhx(str(d / "grid.ghx"), sk, back, err, nullptr, nullptr, 1000000, 1000000) && splitNotesOf(back) == splitNotesOf(sn));
    }
    // Every note a hold of its own length: the list form.
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        for (int k = 0; k < 12000; ++k) b.addCount(k * 3.5, k % 8, 10.0 + k * 0.25, k % 3 ? "" : "Kind " + std::to_string(k % 7), Count(1), k % 5 == 0);
        b.finish();
        CHECK(writeSplitGhx(str(d / "list.ghx"), kSplitOneSection, sn, err, nullptr));
        std::string sk;
        StreamedNotes back;
        CHECK(readSplitGhx(str(d / "list.ghx"), sk, back, err, nullptr, nullptr, 1000000, 1000000) && splitNotesOf(back) == splitNotesOf(sn));
        CHECK(back.types.size() == sn.types.size());
    }
    // Places of many notes: about a million on either side of where they
    // go in frames of their own, and a trillion in one place (Maximum; 300
    // billion with Zstandard, 20 million unpacked) - each note a bit or a
    // record, packed as Zstandard packs a run of the same byte, or in
    // blocks of 2^20 notes, each block coded (Maximum).
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        const uint64_t giant = cm ? 1000000000000ull : stored ? 20000000ull : 300000000000ull;
        const uint64_t counts[] = {(1u << 20) - 1, 1u << 20, (1u << 20) + 1, 3000000, giant, 255, 256, 2};
        Count total;
        for (size_t i = 0; i < std::size(counts); ++i) {
            b.addCount(1000.0 + 10.0 * double(i), int(i % 8), 0, "", Count(counts[i]), false);
            total += Count(counts[i]);
        }
        b.addCount(1040.0, 1, 0, "", Count(7), false);  // beside the trillion
        total += Count(7);
        for (int k = 0; k < 1000; ++k) b.addCount(2000.0 + k, k % 8, 0, "", Count(1), false);
        total += Count(1000);
        b.finish();
        const auto t0 = std::chrono::steady_clock::now();
        GhxWriteStats gs;
        const bool ok = writeSplitGhx(str(d / "giant.ghx"), kSplitOneSection, sn, err, &gs);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) std::printf("    giant.ghx: %s\n", err.c_str());
        CHECK(ok && gs.total == total && secs < 120);
        CHECK(fs::file_size(d / "giant.ghx") < (cm ? (4u << 10) : stored ? (40u << 20) : (12u << 20)));
        if (stored) {  // unpacked, the places of millions too: each note its own 1, or its own record
            const std::string g = slurp(d / "giant.ghx");
            const SplitBits bt = splitBitsOf(g);
            const SplitRecords rc = splitRecordsOf(g);
            CHECK(bits ? bt.ok && Count(bt.notes) == total && Count(bt.said) == total : rc.ok && Count(rc.records) == total);
        }
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "giant.ghx"), info, err) && info.notes == total && info.cells == std::size(counts) + 1 + 1000);
        // Past ten million notes: each place one note counting all of its own.
        std::string sk;
        StreamedNotes back;
        bool listed = false;
        CHECK(readSplitGhx(str(d / "giant.ghx"), sk, back, err, nullptr, &listed, 10000000, 64000000) && listed &&
              !back.preserveIndividualNotes && back.notes.size() == info.cells && splitNotesOf(back) == splitNotesOf(sn) &&
              streamedTotal(back) == total);
        // More places than the game holds: refused, and so said.
        CHECK(!readSplitGhx(str(d / "giant.ghx"), sk, back, err, nullptr, &listed, 10000000, 100) && err == kGhxTooManyRuns);
        // As the game reads it.
        Chart c;
        CHECK(loadChartFile(str(d / "giant.ghx"), "Normal", c, err) && c.playerNotes + c.opponentNotes == total && !c.compressedSpam);
        // Packed with Zstandard: a few kilobytes, read where it is.
        CHECK(writeSplitGhx(str(d / "giant.ghx.zst"), kSplitOneSection, sn, err, nullptr) && isSplitGhxFile(str(d / "giant.ghx.zst")));
        CHECK(fs::file_size(d / "giant.ghx.zst") < 400000);
        std::printf("split (%s): %s notes, %s in one place: %s bytes (.ghx), %s bytes (.ghx.zst), %.2f s\n", name, total.grouped().c_str(),
                    Count(giant).grouped().c_str(),
                    Count(uint64_t(fs::file_size(d / "giant.ghx"))).grouped().c_str(),
                    Count(uint64_t(fs::file_size(d / "giant.ghx.zst"))).grouped().c_str(), secs);
        StreamedNotes packedBack;
        CHECK(readSplitGhx(str(d / "giant.ghx.zst"), sk, packedBack, err, nullptr, &listed, 10000000, 64000000) && listed &&
              splitNotesOf(packedBack) == splitNotesOf(sn));
        CHECK(zst::unpack(str(d / "giant.ghx.zst"), str(d / "giant-unpacked.ghx"), err) &&
              slurp(d / "giant-unpacked.ghx") == slurp(d / "giant.ghx"));
        fs::remove(d / "giant-unpacked.ghx");
        CHECK(!fs::exists(d / "giant.ghx.zst.part.zst") && !fs::exists(d / "giant.ghx.part.zst"));
    }
    // A chart of sections and no notes.
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        b.finish();
        CHECK(writeSplitGhx(str(d / "empty.ghx"), kSplitOneSection, sn, err, nullptr));
        std::string sk;
        StreamedNotes back;
        CHECK(readSplitGhx(str(d / "empty.ghx"), sk, back, err, nullptr, nullptr, 100, 100) && back.notes.empty() &&
              back.rangeStart.size() == 2);
    }
    // Damaged anywhere: turned away, whatever byte it is.
    {
        const std::string good = slurp(d / "song.ghx");
        std::mt19937 rng(305);
        int refused = 0, tries = 0;
        std::vector<size_t> at = {0, 4, 5, 15, 16, 17, 40, good.size() / 2, good.size() - 57, good.size() - 56, good.size() - 30,
                                  good.size() - 8, good.size() - 4, good.size() - 1};
        for (int k = 0; k < 40; ++k) at.push_back(size_t(rng() % good.size()));
        for (const size_t i : at) {
            std::string bad = good;
            bad[i] = char(bad[i] ^ (1 << (rng() % 8)));
            put(d / "bad.ghx", bad);
            std::string sk;
            StreamedNotes sn;
            ++tries;
            if (!readGhxChart(str(d / "bad.ghx"), sk, sn, err)) ++refused;
            else std::printf("    split: a byte changed at %zu, read all the same\n", i);
        }
        CHECK(refused == tries);
        for (const size_t n : {good.size() - 1, good.size() / 2, size_t(20)}) {
            put(d / "bad.ghx", good.substr(0, n));
            std::string sk;
            StreamedNotes sn;
            CHECK(!readGhxChart(str(d / "bad.ghx"), sk, sn, err) && !isGhxChart(str(d / "bad.ghx")));
        }
        put(d / "bad.ghx", good + "x");  // anything after its end
        std::string sk;
        StreamedNotes sn;
        CHECK(!readGhxChart(str(d / "bad.ghx"), sk, sn, err));
        fs::remove(d / "bad.ghx");
    }
    // A stop: nothing written, nothing left.
    {
        GhxProgress gp;
        gp.cancel = true;
        setGhxProgress(&gp);
        const bool w = writeOwnChart(str(d / "stopped.ghx"), sj, nj, saved, err);
        setGhxProgress(nullptr);
        CHECK(!w && err == kGhxStopped && !fs::exists(d / "stopped.ghx") && !fs::exists(d / "stopped.ghx.part"));
    }
    // The converter and the old formats: from it and to it.
    {
        ChartConvertInfo info;
        CHECK(convertChart(str(d / "song.json"), str(d / "conv.ghx"), err, &info) && info.notes == Count(expected) &&
              isSplitGhxFile(str(d / "conv.ghx")));
        CHECK(convertChart(str(d / "song.ghx"), str(d / "conv.ghx.zst"), err, &info) && info.notes == Count(expected) &&
              isSplitGhxFile(str(d / "conv.ghx.zst")));
        Chart a, b, c;
        CHECK(convertChart(str(d / "song.ghx"), str(d / "conv.ghc"), err, &info) && loadChartFile(str(d / "conv.ghc"), "Normal", a, err) &&
              loadChartFile(str(d / "conv.ghx.zst"), "Normal", b, err) && loadChartFile(str(d / "song.ghx"), "Normal", c, err));
        CHECK(sameChart(b, c, why) && a.playerNotes + a.opponentNotes == Count(expected));
    }
}

std::string unhex(std::string_view h) {
    std::string out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) out += char(std::stoi(std::string(h.substr(i, 2)), nullptr, 16));
    return out;
}

// Charts as version 3 (Maximum, 3.0.5 and 3.0.6) wrote them, each place's
// notes one number: the giant chart's 2^80 + 5 in a place, 1,100,000 notes
// at one time and lane, and the chart with all there is.
const char* kSplitV3YottaHex =
    "47485842037aeffffa6ddbf960d8f75ebde2c3ab30ca6ba5da6eb41c8d1fcac9bfd08f96fa7a6f2570d0860dd0c6000000bbbe7223245977"
    "511d5d9df4d9ffffff93427e0f1b";
const char* kSplitV3CountedHex =
    "4748584203eaf37304b4c7916034f79b33cea7825b72dfa2d51f6f59e7026c81821110fffce03b919420a02dc5500000072b1d4a7b3332e0"
    "7e37ffffffffe40b3be3142dfffffff9b800e8f0";
const char* kSplitV3SongHex =
    "4748584203f4fffb5d12b06295dd6d4e203b5ab06ff7ee569e560d82b84198318f9b3a4a3be7fdcc575dc96f78857b111625ad6f563413f1"
    "d6808fb856c367d04a1dc497bf3570a93e268a1479cbe8552cc1d0f317286e8e2cbd3576e9f310a85263599fc577db654cdaffffff793786"
    "57aa266ea4bccb5fb69814ef8fc0b2506a804e76549c132a7000000419974ac683c514ae143ffffffe8cd0907978c333332f11f69db84aea"
    "da4a3333326f6bbc290413694dddb01373f2d336ab2ebfbf5af0c898728cf5d3a6666669dc7434ac7268a8c5638ba2e417bb491996171999"
    "999b2e5fbbb253f49ae177a140b19176d4b0436ee0d6f5d2180d24eca5eb645ee2c8b1352d89d0a6246bc4cc8e3c171f6ccccb472ad04e10"
    "5d9c37ba7cf78a7ffff344238280d78c6b5dc742fc78e39426c3a3243cc718a22f99999a26332542206037a11ae4f98344a22069ae07b283"
    "07b90294a49dab7c0fffffff78f2bcd4fee50fffffd56f221becf9de683c6aebcd8bd07bb067a9f3d30a276d58f9ecfff7cc9ea51d74f15e"
    "81e64515a7d757ebb835c61ef483699efb54430642b17874d684cd96ee6c69c6337a739b7e2059df0c88095f7a399e2b461ba52e566c323e"
    "a1590dee";

// A chart in version 1 (GHX notes > Bits: each note a bit of notes.bin),
// as the first 3.0.5 pull request builds wrote it with Zstandard: written
// the same again, byte for byte.
const char* kSplitV1Json = "{\"song\":{\"song\":\"Version One\",\"bpm\":140,\"speed\":2.1,\"player1\":\"bf\",\"player2\":\"pico\",\"stage\":\"philly\",\"notes\":[{\"mustHitSection\":true,\"sectionNotes\":[[0,0,0],[0,2,0],[0,2,0],[0,2,0],[0,2,0],[0,2,0],[107.142857,1,214.28,\"Hurt Note\"],[214.285714,3,0,true],[321.428571,5,0]]},{\"mustHitSection\":false,\"sectionNotes\":[[1714.285714,4,0],[1714.285714,0,0],[1821.428571,7,53.5],[1928.571428,6,0,\"GF Sing\"]]}],\"events\":[[500,[[\"Hey!\",\"BF\",\"0.5\"]]]]}}";
const char* kSplitV1Hex =
    "474858420100000000000000000000004758463100000000300000000000000030000000000000007b22736f6e67223a2256657273696f6e204f6e65"
    "222c2262706d223a312e34652b30322c227370656564223a322e317da55d104660559d1b02cac675ba48b75fea99060da508b56504a3cc157a72a79c"
    "4758463100000000320000000000000032000000000000007b22706c6179657231223a226266222c22706c6179657232223a227069636f222c227374"
    "616765223a227068696c6c79227dbea62bbca34211b3eab03e77f86573bf95016992f8f8d90adb2e467f651c203e47584631020000004e0000000000"
    "0000780000000000000028b52ffd20782d0200f2c30d11a06f055a19a63ae9bab2435460c2a8ca42e8a22b1c2a062eba6170544ddf936b29b13d83bd"
    "7f1667d095fe6039dfaf36ffc87b8d6c4f03005f8d04afbc538639065d774f6154d0721c61f555901463ebb9ce60781abb528f914b5ede897ba63baa"
    "47584631000000001f000000000000001f000000000000005b5b35652b30322c5b5b2248657921222c224246222c22302e35225d5d5d5db01dd70851"
    "43c8c564dec25ea14730c52aa4a7a758cf062bf01e7fcd4e0f1d214758463100000000170000000000000017000000000000005b2248757274204e6f"
    "7465222c2247462053696e67225df9969e709cf56528fa5468af1998b159ceb5f7c70fa86f4bdee0c880cf4649274758463100000000390000000000"
    "00003900000000000000080000000000000001ae47564301000200000000000003000000000001040000000000000500000000000006000000000200"
    "07000056420000048263d221a6ee0caefa25fd42fe23236f85abef1cf60a22952cd81d06a26715475846310000000039000000000000003900000000"
    "000000020403ffffffffffffffffff01e5fe81e5edb69ba57f9981fe9a92c9e4ca8001a7c0dfc6a492d906cadff095c9a4b21d99afb9bddbed822502"
    "5d6a5e90c6a97749b286cba6ea97eaa6c4e3866e7f9310db505c8464ed0ac2d147584631000200001200000000000000120000000000000045000000"
    "000000000d00000000000000000000000000000000000000090000000000000000000000080001010101010101f98000042042000404edffe1769ab5"
    "dd653957d515b1979231665c50b289993190fb2d9b248234f51d444952310809736f6e672e6a736f6e100000000000000068000000000000000130a5"
    "21877e6f94675a58a005a975f3210fef2ab29d963e7d3d6f8da415ace1eb070a73746167652e6a736f6e78000000000000006a000000000000000132"
    "376eac693a025a95aded74626edc1f09c77e1d37871a80f120e3eed75b38451e0d73656374696f6e732e6a736f6ee200000000000000860000000000"
    "00000178bef38b87dad1e51f12869c847be03878018014f92f5b3352288fc4bb0010a79e0b6576656e74732e6a736f6e680100000000000057000000"
    "00000000011f36fe894218b000dd7c108c243d73f0cc743fb6469ff0a1d6167bc1c00069d0020a74797065732e6a736f6ebf010000000000004f0000"
    "000000000001171a78ffc49bbee1d63127bc5ffb510a8fad564aacdad5c5f20589b8820d2df7f80c6368616e6e656c732e62696e0e02000000000000"
    "710000000000000001390d7cd1546767571fc7bdcea136f21c341cf1efd18d4ca4244263577c20544b9f08726f77732e62696e7f0200000000000071"
    "0000000000000001396f8631464dd9c77910444e23a2e371d6d383fa970c6e5d3160bd3c19ad380f88096e6f7465732e62696ef00200000000000072"
    "000000000000000112244d10fa709451b7c605b3dfadfaea7353c3429d4e5f39b1965fd302a3fb4ec6020708090231336203000000000000f6010000"
    "00000000a99da628d23114725894749c9fafddf1379b4ed0712f5226cc0179979940c1bc4258484701000000";

void testSplit(const fs::path& base) {
    const GhxLayout was = ghxLayout();
    const GhxSplitCodec wasCodec = ghxSplitCodec();
    const GhxSplitNotes wasNotes = ghxSplitNotes();
    setGhxLayout(GhxLayout::Split);
    const fs::path d = base / "split";
    // Each way of writing one: Maximum (the same file whichever form), and
    // Zstandard and None with the notes as bits and as records.
    struct Way {
        GhxSplitCodec codec;
        GhxSplitNotes form;
        const char* name;
    };
    const Way ways[] = {{GhxSplitCodec::Max, GhxSplitNotes::Bits, "max"},
                        {GhxSplitCodec::Zstd, GhxSplitNotes::Bits, "zstd-bits"},
                        {GhxSplitCodec::Zstd, GhxSplitNotes::Records, "zstd-records"},
                        {GhxSplitCodec::None, GhxSplitNotes::Bits, "none-bits"},
                        {GhxSplitCodec::None, GhxSplitNotes::Records, "none-records"}};
    const auto use = [](const Way& w) {
        setGhxSplitCodec(w.codec);
        setGhxSplitNotes(w.form);
    };
    for (const Way& w : ways) testSplitWith(d / w.name, w.codec, w.form);
    std::string err, why, saved;
    put(d / "song.json", splitPsychJson());
    std::string sj;
    StreamedNotes nj;
    CHECK(streamChartSkeleton(str(d / "song.json"), sj, nj, err));
    const uint64_t expected = 5 * 64 + 700 + 2 + 2;
    // Each way, from each other: the same bytes as written from its JSON -
    // Maximum and Zstandard are the unpacked chart packed, nothing lost, and
    // bits and records the same notes.
    for (const Way& w : ways) {
        use(w);
        CHECK(writeOwnChart(str(d / (std::string("from-json-") + w.name + ".ghx")), sj, nj, saved, err));
    }
    setGhxSplitCodec(GhxSplitCodec::Max);
    setGhxSplitNotes(GhxSplitNotes::Records);
    CHECK(writeOwnChart(str(d / "from-json-max-records.ghx"), sj, nj, saved, err) &&
          slurp(d / "from-json-max-records.ghx") == slurp(d / "from-json-max.ghx"));
    for (const Way& from : ways)
        for (const Way& to : ways) {
            use(to);
            const fs::path out = d / (std::string(from.name) + "-to-" + to.name + ".ghx");
            ChartConvertInfo info;
            CHECK(convertChart(str(d / (std::string("from-json-") + from.name + ".ghx")), str(out), err, &info) &&
                  info.notes == Count(expected));
            const bool same = slurp(out) == slurp(d / (std::string("from-json-") + to.name + ".ghx"));
            if (!same) std::printf("    split: %s to %s, not the same bytes\n", from.name, to.name);
            CHECK(same);
            fs::remove(out);
        }
    // Unpacked, each note a record of its own: 1,024 records for its 1,024
    // notes (a stack of 700 is 700 records), each at its own time or the
    // one before; or each its own 1 (or, in a list frame, its kind named).
    {
        const SplitRecords r = splitRecordsOf(slurp(d / "from-json-none-records.ghx"));
        CHECK(r.ok && r.records == expected && r.times > 0 && r.times < r.records);
        const SplitBits bt = splitBitsOf(slurp(d / "from-json-none-bits.ghx"));
        CHECK(bt.ok && bt.notes == expected && bt.said == expected);
        SplitGhxInfo info;
        uint64_t bitBytes = 0;
        CHECK(readSplitGhxInfo(str(d / "from-json-none-bits.ghx"), info, err) && info.version == 1);
        for (const auto& p : info.parts)
            if (p.name == "notes.bin") bitBytes = p.raw;
        CHECK(bitBytes > 0);
        const auto size = [&](const char* n) { return Count(uint64_t(fs::file_size(d / (std::string("from-json-") + n + ".ghx")))).grouped(); };
        std::printf("split: %s notes, %s records unpacked (%s at a time of their own), or %s notes in %s bytes of bits (%s "
                    "frames); Maximum %s bytes, Zstandard %s (bits) or %s (records), None %s or %s\n",
                    Count(expected).grouped().c_str(), Count(r.records).grouped().c_str(), Count(r.times).grouped().c_str(),
                    Count(bt.notes).grouped().c_str(), Count(bitBytes).grouped().c_str(), Count(bt.frames).grouped().c_str(),
                    size("max").c_str(), size("zstd-bits").c_str(), size("zstd-records").c_str(), size("none-bits").c_str(),
                    size("none-records").c_str());
    }
    // Past 2^70 notes (2^80 + 5 in a place, twice): not written - Maximum
    // codes every block of 2^20 notes (version 4), each at least 1/45,426 of
    // a bit, and a file of 2 GiB holds no more than about 8 x 10^20; versions
    // 1 and 2 cannot hold such a place - and nothing is left behind.
    Count huge(1);
    huge.shiftLeft(80);
    huge += Count(5);
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        b.addCount(500.0, 2, 0, "", huge, false);
        b.addCount(500.0, 6, 0, "", Count(3), false);
        b.addCount(750.0, 1, 0, "", huge, false);
        b.finish();
        for (const GhxSplitCodec codec : {GhxSplitCodec::Max, GhxSplitCodec::Zstd})
            for (const GhxSplitNotes f : {GhxSplitNotes::Bits, GhxSplitNotes::Records}) {
                setGhxSplitCodec(codec);
                setGhxSplitNotes(f);
                CHECK(!writeSplitGhx(str(d / "yotta2.ghx"), kSplitOneSection, sn, err, nullptr) && !fs::exists(d / "yotta2.ghx"));
            }
        // As 3.0.5 and 3.0.6 wrote it (version 3: each place's notes one
        // number, 2^80 + 5 in about 80 bits): read as it was, each such place
        // one note with how many - a count the file saves (issue #266).
        put(d / "yotta.ghx", unhex(kSplitV3YottaHex));
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "yotta.ghx"), info, err) && info.version == 3 && info.notes == huge + huge + Count(3));
        std::string sk;
        StreamedNotes back;
        bool listed = false;
        CHECK(readSplitGhx(str(d / "yotta.ghx"), sk, back, err, nullptr, &listed, 1000, 1000) && listed && back.notes.size() == 3 &&
              splitNotesOf(back) == splitNotesOf(sn) && streamedTotal(back) == huge + huge + Count(3) && back.fileCounts);
    }
    // Version 4's blocks: a place's notes grow its stream as they grow - 2^44
    // notes in a place (2^24 blocks) take more than 2^40 (2^20 blocks), each
    // block at least a decision the coder codes - and are read back to the
    // note, the last place's too (coded, not what is left of the total).
    {
        setGhxSplitCodec(GhxSplitCodec::Max);
        uint64_t bytes[2] = {0, 0};
        for (int i = 0; i < 2; ++i) {
            StreamedNotes sn;
            StreamedNotesBuilder b(sn);
            b.beginArray();
            const Count big = Count(uint64_t(1) << (i ? 44 : 40)) + Count(12345);
            b.addCount(100.0, 0, 0, "", Count(1), false);
            b.addCount(200.0, 1, 0, "", big, false);
            b.addCount(300.0, 2, 0, "", Count((uint64_t(1) << 20) + 1), false);
            b.addCount(400.0, 3, 0, "", big, false);  // the last place
            b.finish();
            const fs::path f = d / (i ? "blocks44.ghx" : "blocks40.ghx");
            GhxWriteStats gs;
            CHECK(writeSplitGhx(str(f), kSplitOneSection, sn, err, &gs) && gs.total == big + big + Count((uint64_t(1) << 20) + 2));
            std::string sk;
            StreamedNotes back;
            bool listed = false;
            CHECK(readSplitGhx(str(f), sk, back, err, nullptr, &listed, 1000, 1000) && listed && !back.fileCounts &&
                  splitNotesOf(back) == splitNotesOf(sn) && streamedTotal(back) == gs.total);
            bytes[i] = uint64_t(fs::file_size(f));
        }
        CHECK(bytes[1] >= bytes[0] + 30);
        std::printf("split (Maximum, blocks): 2^40 notes in a place %s bytes, 2^44 %s bytes\n", Count(bytes[0]).grouped().c_str(),
                    Count(bytes[1]).grouped().c_str());
    }
    // A place of more than 2^20 notes in a version 3 file (1,100,000 at one
    // time and lane, the chart ten million notes at most): one note with how
    // many even where every note is read apart, a count the file saves (WR
    // mode counts it once), the rest apart; written again (version 4) every
    // block of it is coded, and it is read back apart, every note its own.
    {
        put(d / "counted.ghx", unhex(kSplitV3CountedHex));
        std::string sk;
        StreamedNotes back;
        bool listed = false;
        CHECK(readSplitGhx(str(d / "counted.ghx"), sk, back, err, nullptr, &listed, 10000000, 64000000) && listed && back.fileCounts);
        CHECK(back.notes.size() == 4 && streamedTotal(back) == Count(1100003));
        Chart c;
        CHECK(loadGhxChart(str(d / "counted.ghx"), "Normal", c, err) && c.fileCounts && !c.compressedSpam);
        CHECK(countsEachOnce(c, kWrCountsOnce) && !countsEachOnce(c, kWrCountsEvery) && c.playerNotes + c.opponentNotes == Count(1100003));
        setGhxSplitCodec(GhxSplitCodec::Max);
        GhxWriteStats gs;
        CHECK(writeSplitGhx(str(d / "counted4.ghx"), sk, back, err, &gs) && gs.total == Count(1100003));
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "counted4.ghx"), info, err) && info.version == 4 && info.notes == Count(1100003));
        StreamedNotes again;
        CHECK(readSplitGhx(str(d / "counted4.ghx"), sk, again, err, nullptr, &listed, 10000000, 64000000) && !listed &&
              !again.fileCounts && again.notes.size() == 1100003 && splitNotesOf(again) == splitNotesOf(back));
        Chart c4;
        CHECK(loadGhxChart(str(d / "counted4.ghx"), "Normal", c4, err) && !c4.fileCounts && !countsEachOnce(c4, kWrCountsOnce) &&
              c4.playerNotes + c4.opponentNotes == Count(1100003));
    }
    // The chart with all there is as version 3 wrote it (Maximum, 3.0.5 and
    // 3.0.6): read as it was - no place past 2^20 notes, so no count the
    // file saves - the same notes and files as version 4 writes now.
    {
        put(d / "song3.ghx", unhex(kSplitV3SongHex));
        put(d / "song3.json", splitPsychJson());
        std::string sj, sk3, sk4;
        StreamedNotes nj, back3, back4;
        CHECK(streamChartSkeleton(str(d / "song3.json"), sj, nj, err));
        CHECK(readSplitGhx(str(d / "song3.ghx"), sk3, back3, err, nullptr, nullptr, 10000000, 64000000) && !back3.fileCounts &&
              splitNotesOf(back3) == splitNotesOf(nj));
        setGhxSplitCodec(GhxSplitCodec::Max);
        std::string saved;
        CHECK(writeOwnChart(str(d / "song4.ghx"), sj, nj, saved, err, nullptr));
        CHECK(readSplitGhx(str(d / "song4.ghx"), sk4, back4, err, nullptr, nullptr, 10000000, 64000000) && sk4 == sk3 &&
              splitNotesOf(back4) == splitNotesOf(back3));
    }
    // Version 1 (each note a bit): read as it was, and written the same,
    // byte for byte, by the bits' writer of now.
    {
        put(d / "v1.ghx", unhex(kSplitV1Hex));
        put(d / "v1.json", kSplitV1Json);
        SplitGhxInfo info;
        CHECK(readSplitGhxInfo(str(d / "v1.ghx"), info, err) && info.version == 1 && info.notes == Count(13));
        std::string s1, s2;
        StreamedNotes n1, n2;
        CHECK(readGhxChart(str(d / "v1.ghx"), s1, n1, err) && streamChartSkeleton(str(d / "v1.json"), s2, n2, err) &&
              splitNotesOf(n1) == splitNotesOf(n2));
        Chart a, c;
        CHECK(loadChartFile(str(d / "v1.ghx"), "Normal", a, err) && loadChartFile(str(d / "v1.json"), "Normal", c, err) &&
              a.playerNotes + a.opponentNotes == Count(13) && a.title == "Version One" && a.stage == "philly");
        for (const Way& w : ways) {
            use(w);
            CHECK(convertChart(str(d / "v1.ghx"), str(d / (std::string("v1-") + w.name + ".ghx")), err, nullptr) &&
                  convertChart(str(d / "v1.json"), str(d / (std::string("v1-json-") + w.name + ".ghx")), err, nullptr) &&
                  slurp(d / (std::string("v1-") + w.name + ".ghx")) == slurp(d / (std::string("v1-json-") + w.name + ".ghx")));
        }
        CHECK(slurp(d / "v1-json-zstd-bits.ghx") == unhex(kSplitV1Hex) && slurp(d / "v1-zstd-bits.ghx") == unhex(kSplitV1Hex));
        // Damaged, as any: turned away.
        std::string bad = unhex(kSplitV1Hex);
        bad[bad.size() / 2] = char(bad[bad.size() / 2] ^ 4);
        put(d / "v1-bad.ghx", bad);
        std::string sk;
        StreamedNotes sn;
        CHECK(!readGhxChart(str(d / "v1-bad.ghx"), sk, sn, err));
    }
    // Records, as up to 3.0.4: GHX's own layout, unchanged.
    setGhxLayout(GhxLayout::Records);
    {
        CHECK(writeOwnChart(str(d / "records.ghx"), sj, nj, saved, err) && !isSplitGhxFile(str(d / "records.ghx")) &&
              isGhxChart(str(d / "records.ghx")));
        Chart a, b;
        CHECK(loadChartFile(str(d / "records.ghx"), "Normal", a, err) && loadChartFile(str(d / "from-json-max.ghx"), "Normal", b, err) &&
              sameChart(a, b, why));
    }
    setGhxSplitCodec(wasCodec);
    setGhxSplitNotes(wasNotes);
    setGhxLayout(was);
}

void testLayered(const fs::path& base) {
    const fs::path d = base / "layered";
    fs::create_directories(d);
    auto zcomp = [](std::string_view src) {
        std::string out(ZSTD_compressBound(src.size()), '\0');
        const size_t n = ZSTD_compress(out.data(), out.size(), src.data(), src.size(), 1);
        CHECK(!ZSTD_isError(n));
        out.resize(n);
        return out;
    };
    auto appendLe = [](std::string& out, uint64_t v, int width) {
        for (int i = 0; i < width; ++i) out += char((v >> (8 * i)) & 0xFFu);
    };
    auto appendBlock = [&](std::string& out, uint16_t sec, uint8_t width, uint16_t depth, double anchor, std::string_view frame) {
        appendLe(out, sec, 2);
        appendLe(out, width, 1);
        appendLe(out, depth, 2);
        appendLe(out, frame.size(), 4);
        appendLe(out, layered::bitCast<uint64_t>(anchor), 8);
        out.append(frame);
    };
    auto makeHeader = [&](std::string_view manifest) {
        std::string out = "GHXL0001";
        appendLe(out, manifest.size(), 4);
        out.append(manifest);
        return out;
    };
    auto makeWidth16 = [&](double t, uint8_t noteData, float hold, uint8_t typeId, uint8_t alt) {
        std::string r;
        appendLe(r, layered::bitCast<uint64_t>(t), 8);
        r += char(noteData);
        appendLe(r, layered::bitCast<uint32_t>(hold), 4);
        r += char(typeId);
        r += char(alt);
        r += char(0);
        return r;
    };

    const std::string manifest =
        R"({"song":{"song":"Layered Song","player2":"dad","stage":"stage","bpm":120,"speed":2,"keyCount":6,)"
        R"("notes":[{"mustHitSection":true,"sectionNotes":[{"__gh_stream":0}]},{"mustHitSection":true,"sectionNotes":[{"__gh_stream":1}]}]},)"
        R"("types":["Hurt Note"]})";
    {
        std::string file = makeHeader(manifest);
        const std::string w16 = makeWidth16(100.0, 10, 25.0f, 1, 1) + makeWidth16(100.4, 10, 0.0f, 0, 0);
        appendBlock(file, 0, 16, 1, 100.0, zcomp(w16));
        const std::string inner = zcomp(std::string(2, '\x05'));
        appendBlock(file, 1, 1, 2, 2500.0, zcomp(inner + inner + inner));
        const fs::path p = d / "valid-layered.ghx";
        put(p, file);
        CHECK(isGhxChart(str(p)));
        const ChartPeek pk = peekGhxChart(str(p));
        CHECK(pk.isChart && pk.song == "Layered Song" && pk.player2 == "dad" && pk.stage == "stage");
        Chart c;
        std::string err;
        CHECK(loadChartFile(str(p), "Normal", c, err) && err.empty() && c.keys == 6 && c.notes.size() == 3);
        if (c.notes.size() == 3) {
            CHECK(c.notes[0].time == 100.0 && c.notes[0].lane == 4 && c.notes[0].side == 0 && c.notes[0].length == 25.0f &&
                  c.notes[0].type < c.noteTypes.size() && c.noteTypes[c.notes[0].type] == "Hurt Note" &&
                  (c.notes[0].flags & kFlagAlt) != 0);
            CHECK(c.notes[1].time == 100.4 && c.notes[1].lane == 4 && c.notes[1].side == 0 && c.notes[1].length == 0.0f);
            CHECK(c.notes[2].time == 2500.0 && c.countOf(c.notes[2]) == Count(6));
        }
        CHECK(c.opponentNotes + c.playerNotes == Count(8));
    }

    // Valid empty GHXL chart (0 blocks) must load cleanly.
    {
        const fs::path p = d / "empty-layered.ghx";
        put(p, makeHeader(manifest));
        Chart c;
        std::string err;
        CHECK(loadChartFile(str(p), "Normal", c, err) && (c.opponentNotes + c.playerNotes) == Count(0));
    }

    // Manifest > 1 MiB must be accepted cleanly.
    {
        const std::string bigManifest =
            R"({"song":{"song":"Big Manifest","bpm":120,"speed":2,"notes":[{"mustHitSection":true,"sectionNotes":[{"__gh_stream":0}]}]},)"
            R"("pad":")" + std::string(1100000, 'a') + R"(","types":[]})";
        std::string file = makeHeader(bigManifest);
        appendBlock(file, 0, 1, 1, 500.0, zcomp(std::string(1, '\x02')));
        const fs::path p = d / "bigmanifest-layered.ghx";
        put(p, file);
        std::string sk, err;
        StreamedNotes sn;
        CHECK(readGhxChart(str(p), sk, sn, err) && sn.notes.size() == 1);
    }

    // Malformed nested width-1 block with nonzero delta (even with 1 copy per layer) must be rejected.
    {
        std::string file = makeHeader(manifest);
        appendBlock(file, 0, 1, 2, 100.0, zcomp(zcomp(std::string(1, '\x08'))));
        const fs::path p = d / "badnested-layered.ghx";
        put(p, file);
        std::string sk, err;
        StreamedNotes sn;
        CHECK(!readGhxChart(str(p), sk, sn, err));
    }
}
}  // namespace

void runGhxTests() {
    const fs::path base = fs::temp_directory_path() / "gh_ghx_tests";
    fs::remove_all(base);
    fs::create_directories(base);
    testNoteShapes();
    testTemporalBounds();
    testSha256();
    testSha256Many();
#ifdef GH_ENABLE_GHX
    testReferenceFiles(base);
    testStrictExports(base);
#endif
    testEngineWriter(base);
    testWriter(base);
    testOwnChartAndCache(base);
    testListed(base);
    testPacked(base);
    testRepeatEnd(base);
    testPackedWrite(base);
    testPast64(base);
    testSplit(base);
    testLayered(base);
    fs::remove_all(base);
}

#else
void runGhxTests() {} // GHX not compiled in this configuration.
#endif
