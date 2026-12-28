#include "ghx_chart.hpp"
#include "ghx_gameplay_note.hpp"
#include "count_charts.hpp"
#include "session.hpp"
#include "song_scan.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace gh;
static void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void checkGameplayNotes() {
    using namespace gh::ghx_detail;
    GameplayNote note;
    check(integerTriplet("[999999999999999,2047,42]", note) &&
          note.time == 999999999999999.0 && note.lane == 2047 && note.length == 42,
          "large integer triplet changed");
    for (const char* value : {"[1000000000000000,0,0]", "[01,0,0]", "[1,2.0,0]",
                              "[1,2,]", "[1,2,0]x]", "[1,2,0,true]", "[1,2048,0]"})
        check(!integerTriplet(value,note), "unexpected compact gameplay path");
    json::Document scratch;
    const auto typed = parseRecord(R"([1.25,7,3e-1,"Hurt Note"])", scratch);
    const auto alt = parseRecord("[12,2,0,true]", scratch);
    const auto plain = parseRecord("[12,2,0]", scratch);
    const auto escaped = parseRecord(R"([12,2,0,"A\u0042"])", scratch);
    check(typed.type == "Hurt Note" && typed.time == 1.25 && typed.length == 0.3 &&
          alt.alt && alt.type.empty() && !plain.alt && plain.type.empty() && escaped.type == "AB",
          "typed notes or scratch lifetime changed");
    // Sustains the game cannot hold are taps, a type named by a number is
    // none: as in the JSON (issue #187).
    for (const char* value : {"[1,1,-36.3750000000031]", "[1,1,-1]", "[1,1,1e-60]", "[1,1,1e50]", "[1,1,0,3]"}) {
        const auto tap = parseRecord(value, scratch);
        check(tap.time == 1 && tap.lane == 1 && tap.length == 0 && tap.type.empty() && !tap.alt, "a tap of the JSON's changed");
    }
    for (const char* value : {"[1,2048,0]", "[1,-1,0]", "[1,1,0,{}]", "[1,1,0,[]]", "[1,1,0,true,null]",
                              "[1.5,2048,0]", "[1.5,-1,0]", "[1.5,1.5,0]", "[1e400,1,0]"}) {
        bool refused=false;
        try { (void)parseRecord(value, scratch); }
        catch (const std::runtime_error&) { refused=true; }
        check(refused, "invalid gameplay record admitted");
    }
    // Three plain numbers skip the document: the values must be the
    // document's to the bit (the parser's own number reader on both sides).
    const auto viaDocument = [&](const std::string& raw) {
        check(scratch.parse(raw), "triplet fixture is not JSON");
        const auto& n = scratch.root();
        GameplayNote out;
        numericFields(out, scratch.at(n, 0).num, scratch.at(n, 1).num, scratch.at(n, 2).num);
        return out;
    };
    std::vector<std::string> triplets{"[0.0,0,0]", "[-0.0,3,0.5]", "[1234.5678,3,0]", "[1e3,1,2.5e2]", "[1E3,1,2.5E+2]",
                                      "[12345678901234567.5,1,0]", "[0.12345678901234567890123,2,1e-400]", "[1e300,1,1e39]",
                                      "[5.,1,.5]", "[-12.75,0,-1]", "[3.0,7.0,100.25]", "[123456789012345678901234,4,7.25]",
                                      "[0.000000000000000000000000001,5,1e-30]", "[9007199254740993.0,6,0.1]"};
    std::mt19937_64 rng(251);
    char text[160];
    for (int i = 0; i < 20000; ++i) {
        const double t = std::ldexp(double(rng() >> 11), -int(rng() % 40));
        const double l = (rng() & 3) ? 0.0 : std::ldexp(double(rng() >> 11), -int(rng() % 50));
        const int digits = int(rng() % 18), lane = int(rng() % kNoteDataValues);
        if (i & 1) std::snprintf(text, sizeof text, "[%.*f,%d,%.*f]", digits, t, lane, digits, l);
        else std::snprintf(text, sizeof text, "[%.17g,%d,%.17g]", t, lane, l);
        triplets.emplace_back(text);
    }
    for (const auto& raw : triplets) {
        double v[3];
        check(numberTriplet(raw, v), "a plain triplet missed its path");
        const auto fast = parseRecord(raw, scratch), slow = viaDocument(raw);
        check(std::memcmp(&fast.time, &slow.time, sizeof(double)) == 0 &&
              std::memcmp(&fast.length, &slow.length, sizeof(double)) == 0 && fast.lane == slow.lane &&
              fast.type.empty() && !fast.alt, "a plain triplet read otherwise than the JSON parser reads it");
    }
    for (const char* value : {"[1,2,0,true]", "[1, 2,0]", "[1,2,0] ", "[1,2]", "[1,2,0,]", "[NaN,1,0]", "[1,true,0]",
                              "[[1],2,0]", "[1,2,0]]", "[1,2,\"x\"]", "[-Infinity,1,0]", "[1.5e,1,0]"}) {
        double v[3];
        check(!numberTriplet(value, v), "unexpected plain triplet path");
    }
}
int main(int argc,char** argv) {
    try {
        checkGameplayNotes();
        check(argc==5,"expected valid plain, indexed compact, corrupt and unsupported fixtures");
        // plain (GHXE), indexed (GHXZ) and preset.ghx beside them (GHXD, GHX a027d54).
        const std::string preset=(std::filesystem::path(argv[1]).parent_path()/"preset.ghx").string();
        check(std::filesystem::exists(preset),"expected preset.ghx beside plain.ghx");
        const std::string valid[]={argv[1],argv[2],preset};
        for(int i=1;i<=3;++i) {
            const std::string& path=valid[i-1];
            Chart c;std::string err;
            check(isGhxChart(path),"GHX not detected");
            auto peek=peekChart(path);
            check(peek.isChart && peek.song=="GHX fixture","GHX metadata peek failed");
            if(!loadChartFile(path,"Hard",c,err))throw std::runtime_error(err);
            check(c.preserveIndividualNotes && !c.compressedSpam,"strict flag missing");
            check(c.notes.size()==5 && c.rawNoteCount==Count(5),"record count mismatch");
            check(c.playerNotes+c.opponentNotes==Count(5),"side count mismatch");
            unsigned duplicates=0,holds=0;
            for(const auto& n:c.notes) {
                check(n.count32()==1 && !(n.flags&kFlagBigCount),"merged or multiplied note");
                if(n.time==100 && n.lane==0)++duplicates;
                if(n.length==25)++holds;
            }
            check(duplicates==2 && holds==1,"duplicate or short sustain lost");
            c.finalize(120);
            check(c.notes.size()==5,"second finalize merged notes");
            Session session;SessionConfig config;config.botplay=true;
            session.init(c,config);
            for(double t=-1000;t<=c.lengthMs+1000;t+=4) {session.update(t);session.events.clear();}
            check(session.misses==0 && session.allResolved(),"botplay did not resolve individual records");
            std::cout<<"GHX "<<i<<" loaded 5 unit records, duplicate and sustain checks passed\n";
        }
        for(int i=3;i<=4;++i) {
            Chart c;c.title="unchanged";std::string err;
            check(!loadChartFile(argv[i],"Hard",c,err),"invalid GHX accepted");
            check(c.title=="unchanged","failed load mutated chart");
        }
        auto root=std::filesystem::path(argv[1]).parent_path()/"songs";
#ifdef GH_GHX_PORTABLE_READER
        check(!isGhxChart((root/"ghx-sections"/"ghx-sections.ghx").string()),
              "portable scanner advertised a chart that requires paging");
        const auto dest=root.parent_path()/"unsupported-write.ghx";
        check(!std::filesystem::exists(dest),"test destination already exists");
        std::string error;
        check(!writeExplicitJsonGhx(argv[1],dest.string(),error)&&!std::filesystem::exists(dest)&&
              error.find("disabled")!=std::string::npos,"portable reader unexpectedly enabled writing");
#endif
        SongScan scan;scanSongsDir(root.string(),scan);
        bool found=false;
        for(const auto& song:scan.songs)for(const auto& chart:song.chartPaths)
            if(hasGhxExtension(chart))found=true;
        check(found,"GHX-only song not found by library scanner");
        const auto loose=root.parent_path()/"loose-autochart";
        SongScan saved;scanSongsDir(loose.string(),saved);
        check(saved.songs.size()==1,"loose audio song missing");
        const auto& entry=saved.songs.front();
        check(entry.diffs.size()==4 && entry.chartPaths.size()==4 && entry.diffs.back()=="AutoChart Hard",
              "unmarked or paged AutoChart advertised, or saved GHX missing");
        const auto& input=entry.chartPaths.back();
        Chart marked;std::string why;
        check(loadChartFile(input,"AutoChart Hard",marked,why) && marked.autoCharted &&
              marked.preserveIndividualNotes && marked.notes.size()==5,"saved AutoChart flag or notes lost");
        // An AutoChart chart is never written without its mark (2.9.0): as a
        // .ghc it is refused; as a .ghx it is written, marked as it was.
        {
            const auto target=loose/"converted.ghc";
            why.clear();
            check(!convertChart(input,target.string(),why) && why.find("AutoChart")!=std::string::npos &&
                  !std::filesystem::exists(target),"conversion lost AutoChart provenance");
            const auto copy=loose/"converted.ghx";
            why.clear();
            Chart back;
            check(convertChart(input,copy.string(),why) && loadChartFile(copy.string(),"AutoChart Hard",back,why) &&
                  back.autoCharted && back.notes.size()==marked.notes.size(),"AutoChart .ghx copy lost its mark");
            std::filesystem::remove(copy);
        }
        std::cout<<"GHX library discovery and AutoChart provenance passed\n";
        return 0;
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
