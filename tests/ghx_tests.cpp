// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The game's own chart format, .ghx (issue #114): the files the GHX
// repository's own packers make - every revision and kind - read as the JSON
// they came from; the game's writer makes files that read back the same, one
// record a note; damaged files are turned away; the old formats become .ghx.

#ifdef GH_ENABLE_GHX
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "chart.hpp"
#include "chart_stream.hpp"
#include "common.hpp"
#include "count_charts.hpp"
#include "ghx_chart.hpp"
#include "ghx_editor.hpp"
#include "ghx/reader.hpp"
#include "sniff.hpp"
#include "sha256.hpp"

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
    CHECK(!writeExplicitJsonGhx(str(src),str(dst),err)&&slurp(dst)==original);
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
    sn.notes.front().stack=2;
    CHECK(!writeGhx(str(rejected),skeleton,sn,err)&&!fs::exists(rejected));
    sn.notes.front().stack=1;
    sn.compressedSpam=true;
    CHECK(!writeGhx(str(rejected),skeleton,sn,err)&&!fs::exists(rejected));
    sn.compressedSpam=false;
    CHECK(!writeGhx(str(rejected),skeleton,sn,err,nullptr,true)&&!fs::exists(rejected));
    std::string saved;
    CHECK(!convertLegacyToGhx(str(base/"legacy.ghc"),saved,err));
    if(loaded){
        Chart grouped=chart;
        grouped.setCount(grouped.notes.front(),Count(1000));
        CHECK(!writeChartAsOwn(str(rejected),grouped,saved,err)&&!fs::exists(rejected));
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
                          "[1,2,3,{\"a\":1}]", "[1,2,3,[4]]", "[0.25,7,0,\"\",\"x\"]"};
    for (const char* n : good) CHECK(ok(n));
    const char* bad[] = {"[1,2.5,3]", "[1,2E5,3]", "[1,2]", "[\"1\",2,3]", "[1,2,3,]", "[01,2,3]", "[1,2,3,\"\\ud800\"]",
                         "[1,2,3,\"\xC0\x80\"]", "[1,2,3,\"\xED\xA0\x80\"]", "[1,2,3,tru]", "[1,2,3] x", "[1,2,3,{\"a\":1,\"a\":2}]",
                         "[1,2,1e]", "[1,2,3,\"a\x01\"]", "[1,2,3,\"\\q\"]", "[1,2,-]", "[1,2,3", "{\"a\":[1,2,3]}", "[1,true,3]",
                         "[1,2,3,\"\\u12\"]", "[1,2,3,\"\xF4\x90\x80\x80\"]", "[.5,1,0]", "[1,2,3,nul]"};
    for (const char* n : bad) CHECK(!ok(n));
    CHECK(!ok(std::string("[1,2,3,\"a\0b\"]", 13)));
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

}  // namespace

void runGhxTests() {
    const fs::path base = fs::temp_directory_path() / "gh_ghx_tests";
    fs::remove_all(base);
    fs::create_directories(base);
    testNoteShapes();
    testSha256();
    testReferenceFiles(base);
    testStrictExports(base);
    fs::remove_all(base);
}

#else
void runGhxTests() {} // Native GHX not compiled in this configuration.
#endif
