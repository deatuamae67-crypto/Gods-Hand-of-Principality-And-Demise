// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
#include "ghxs_source.hpp"
#include "ghx_layered.hpp"
#include "chart_stream.hpp"
#include "ghx_chart.hpp"
#include "ghx_listed.hpp"
#include "ghx_split.hpp"
#include "json.hpp"
#include <algorithm>
#include <functional>
#include <cctype>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <filesystem>
#include <stdexcept>
#include "chart_binary.hpp"
#include "bigit_chart.hpp"
#include "count_charts.hpp"
#include "common.hpp"
#include "zst_file.hpp"
#include "vfs.hpp"
#if defined(GH_ENABLE_GHX) || defined(GH_GHX_PORTABLE_READER)
#include "ghx/reader.hpp"
#include "ghx_gameplay_note.hpp"
#ifdef GH_ENABLE_GHX
#include "ghx/writer.hpp"
#include "ghx_pages.hpp"
#include "ghx_editor.hpp"
#include "ghx_physical.hpp"
#include "thr_chart.hpp"
#endif
#include <charconv>
#include <locale>
#include <sstream>
#include <iomanip>
#include <fstream>
#include "json.hpp"
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#endif

#ifdef GH_GXT_TRIAL
#include "ghx_wr.hpp"
#endif
#ifdef GH_ENABLE_GHX
#include "ghx_wr_create.hpp"
#endif
namespace gh {
#ifdef GH_ENABLE_GHX
void exportWrSnapshot(const std::string& path,const std::string& lines,size_t expected) {
    namespace fs=std::filesystem;
    const auto dest=fs::u8path(path);
    auto dir=dest;
    dir+=".writing";
    if(!endsWithI(path,".ghx5wr") || fs::exists(fs::symlink_status(dest)) || !fs::create_directory(dir))
        throw std::runtime_error("Choose a new GHX5WR destination");
    const auto temp=dir/"check.ghx5wr";
    struct Cleanup {
        fs::path file,folder;
        ~Cleanup(){std::error_code ec;fs::remove(file,ec);fs::remove(folder,ec);}
    } cleanup{temp,dir};
    std::istringstream source(lines);
    std::ofstream out(temp,std::ios::binary);
    out.exceptions(std::ios::badbit|std::ios::failbit);
    createWr(source,out);
    out.close();
    const auto bytes=temp.u8string();
    if(!expected || ghxDeclaredNotes(std::string(bytes.begin(),bytes.end()))!=expected)
        throw std::runtime_error("GHX5WR verification failed");
    if(fs::exists(fs::symlink_status(dest)))throw std::runtime_error("GHX5WR destination exists");
    fs::rename(temp,dest);
}
#endif
bool hasGhxExtension(const std::string& path) {
#ifdef GH_ENABLE_GHX
    if(isGhxsExtension(path)||endsWithI(path,".ghx5wr"))return true;
#endif
    // <chart>.ghx.zst: packed with Zstandard, read where it is (zst_file.hpp).
    return endsWithI(path,".ghx5d") || endsWithI(path,".ghx") || zst::isPackedChart(path);
}
bool isWritableGhxName(const std::string& path) {return endsWithI(path,".ghx")||zst::isPackedChart(path);}
namespace {
// A split .ghx (3.0.5, ghx_split.hpp) is read by the engine's own reader in
// every build: up to ten million notes each one of its own, past them each
// place one note counting all of its notes, 64 million places at most (as a
// records .ghx: ten million records, then 64 million runs).
constexpr uint64_t kSplitEach=10000000,kSplitPlaces=64000000;
struct SplitNames {
    bool ok=false,autochart=false;
    uint64_t notes=0;
    std::string song,player2,stage;
};
#ifdef GH_GXT_TRIAL
static SplitNames importGxt(const std::string& path, std::string* skeleton=nullptr, StreamedNotes* sn=nullptr) {
    std::string bytes;
    if (!vfs::read(path,bytes,UINT32_MAX-1ULL)) throw std::runtime_error("cannot read GXT bundle");
    const bool strict=endsWithI(path,".wr.gxt.ghx");
#ifndef GH_GXT_STRICT_READER
    if(strict) throw std::runtime_error("WR validation requires bundled GXT reader");
#endif
    ghx_trial::Bundle chart(std::span<const unsigned char>(
        reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()),UINT32_MAX,bytes.size()
#ifdef GH_GXT_STRICT_READER
        ,strict
#endif
    );
    if(strict) ghx_trial::validate_wr(chart);
    if(skeleton && sn) ghx_trial::import_chart(chart,*skeleton,*sn);
    json::Document d;
    if(!d.parse(chart.metadata().at("song.json"))) throw std::runtime_error("invalid GXT song");
    SplitNames look;
    look.song=d.strOr(d.get(d.root(),"song"),"");
    look.player2=d.strOr(d.get(d.root(),"player2"),"");
    look.stage=d.strOr(d.get(d.root(),"stage"),"");
    look.notes=chart.count();
    look.ok=true;
    look.autochart=json::Document::boolean(d.get(d.root(),"autochart"),false);
    return look;
}
#endif
bool usesSplitLoader(const std::string& path) {
#ifdef GH_GXT_TRIAL
    if(endsWithI(path,".gxt.ghx"))return true;
#endif
    return isSplitGhxFile(path);
}
SplitNames splitNames(const std::string& path) {
#ifdef GH_GXT_TRIAL
    if(endsWithI(path,".gxt.ghx")) {
        try { return importGxt(path); }
        catch(const std::exception&) { return {}; }
    }
#endif
    SplitNames n;
    SplitGhxInfo info;std::string err;
    if(!readSplitGhxInfo(path,info,err))return n;
    n.ok=true;n.notes=info.notes.sat64();
    json::Document song,stage;
    if(song.parse(info.song)&&song.root().type==json::Type::Object) {
        n.song=song.strOr(song.get(song.root(),"song"),song.strOr(song.get(song.root(),"songName"),""));
        n.autochart=json::Document::boolean(song.get(song.root(),"autochart"),false);
    }
    if(stage.parse(info.stage)&&stage.root().type==json::Type::Object) {
        n.player2=stage.strOr(stage.get(stage.root(),"player2"),"");
        n.stage=stage.strOr(stage.get(stage.root(),"stage"),"");
    }
    return n;
}
bool readSplit(const std::string& path,std::string& skeleton,StreamedNotes& sn,std::string& err,bool* autoChart,bool* listed) {
#ifdef GH_GXT_TRIAL
    if(endsWithI(path,".gxt.ghx")) {
        try {
            auto info=importGxt(path,&skeleton,&sn);
            if(autoChart)*autoChart=info.autochart;
            if(listed)*listed=false;
            return true;
        } catch(const std::exception& e){err=e.what();return false;}
    }
#endif
    return readSplitGhx(path,skeleton,sn,err,autoChart,listed,kSplitEach,kSplitPlaces);
}
}
#if defined(GH_ENABLE_GHX) || defined(GH_GHX_PORTABLE_READER)
namespace {
// Every GHX reader the game opens takes a chart packed with Zstandard from
// its frames, nothing unpacked to the disk (GHX's reader asks this first).
// A mod's chart read inside its zip (vfs.hpp) is taken from there too.
std::unique_ptr<std::streambuf> packedSource(const std::filesystem::path& p) {
    const auto u=p.u8string();
    const std::string s(u.begin(),u.end());
    if(!endsWithI(s,".zst"))return vfs::openStreambuf(s);
    return zst::openStreambuf(s);
}
const bool packedSourceSet=(ghx::set_source_opener(&packedSource),true);
constexpr uint64_t residentBudget=10000000;
// Past residentBudget a chart is read run by run (ghx_listed.hpp): each run
// of the same record one note counting all of it. This many runs at most.
constexpr uint64_t listedRuns=64000000;
uint64_t scanLimit() {
#ifdef GH_ENABLE_GHX
    return ghxDesktopAdmission().maxNotes;
#else
    return residentBudget;
#endif
}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
std::filesystem::path utf8path(const std::string& path) {
    return std::filesystem::path(std::u8string(path.begin(),path.end()));
}
const json::Value& songOf(const json::Document& doc) {
    auto chart=doc.get(doc.root(),"chart");
    require(chart && chart->type==json::Type::Object,"missing GHX chart");
    auto song=doc.get(*chart,"song");
    require(song && song->type==json::Type::Object,"missing GHX song");
    return *song;
}
const json::Value& layeredSongOf(const json::Document& doc) {
    auto song=doc.get(doc.root(),"song");
    require(song && song->type==json::Type::Object,"missing GHX song");
    return *song;
}
void member(std::string& out,std::string_view name,bool& first) {
    if(!first)out+=',';
    first=false;json::Document::dumpString(name,out);out+=':';
}
}
namespace {
// Every record of a GHX in order, as Reader::visit_all gives them. A paged
// file's blocks are unpacked and checked on up to four threads, a few
// blocks ahead of the visitor (GHX's own parallel admission: each block's
// hash, record framing, note shapes and temporal bounds on its thread, the
// order, sections and counts here, as visit_all checks them); the visitor
// still runs here, record by record. An older layout, or one block, is read
// one block at a time.
uint64_t visitAllRecords(ghx::Reader& reader,const std::function<void(const ghx::NoteRecord&)>& visit,uint64_t budget) {
    const unsigned threads=std::thread::hardware_concurrency();
    const unsigned workers=std::clamp(threads?threads:1u,1u,4u);
    if(reader.base_revision()<3||reader.blocks()<2||workers<2)return reader.visit_all(visit,budget);
    return reader.visit_all_addressed_parallel(
        [&](std::size_t,uint64_t,std::size_t,const ghx::NoteRecord& r){visit(r);},budget,workers,size_t(64)<<20);
}
// What a GHX says it is (ghx::Reader::summary: its header, footer and
// manifest, the manifest's hash checked), kept for the session: a song list
// asks it of each file several times (a chart? its song's name? AutoChart's?)
// and again on each visit, each a look at the frames of a .ghx.zst. A few
// numbers and names; nothing of its notes.
struct GhxLook {
    bool ok=false;  // a GHX this build reads
    unsigned revision=0,base=0;
    uint64_t notes=0;
    bool named=false,songOk=false;  // its song's names looked for, found
    std::string song,player2,stage;
    bool autochart=false;
    bool split=false;  // the split layout (ghx_split.hpp)
};
// The same file as when it was looked at: in a zip, its size and CRC-32 (the
// zip's directory says them); else its size, time and both ends (a GHX's
// header and the footer with its manifest's hash; a .ghx.zst's seek table).
bool lookKey(const std::string& path,std::string& key) {
    uint64_t size=0;
    if(vfs::inZip(path)) {
        uint32_t crc=0;
        if(!vfs::entryCrc(path,size,crc))return false;
        key="z"+std::to_string(size)+':'+std::to_string(crc);
        return true;
    }
    std::filesystem::file_time_type t;
    std::string head,tail;
    if(!vfs::fileSize(path,size)||!vfs::writeTime(path,t)||!vfs::readEnds(path,8,64,head,tail))return false;
    // The clock's own count (libc++ keeps it in 128 bits, which to_string does not take).
    key=std::to_string(size)+':'+std::to_string(static_cast<long long>(t.time_since_epoch().count()))+':'+head+tail;
    return true;
}
bool isLayeredSource(const std::string& path) {
    std::string head;
    return vfs::readHead(path,head,8) && head=="GHXL0001";
}
GhxLook readLook(const std::string& path,bool names) {
    GhxLook look;
    if(isLayeredSource(path)) {
        try {
            auto stream=vfs::openStreambuf(path);
            std::ifstream disk;
            if(!stream)disk.open(utf8path(path),std::ios::binary);
            std::istream in(stream ? stream.get() : static_cast<std::streambuf*>(disk.rdbuf()));
            json::Document doc;
            if(!doc.parse(layered::header(in)))return look;
            const auto& song=layeredSongOf(doc);
            look.song=doc.strOr(doc.get(song,"song"),doc.strOr(doc.get(song,"songName"),""));
            look.player2=doc.strOr(doc.get(song,"player2"),"");
            look.stage=doc.strOr(doc.get(song,"stage"),"");
            look.autochart=json::Document::boolean(doc.get(song,"autochart"),false);
            look.ok=look.named=look.songOk=look.split=true;
            look.notes=0; // no total declared in this format
        } catch(const std::exception&) {}
        return look;
    }
#ifdef GH_ENABLE_GHX
    if(endsWithI(path,".ghx5wr")){
        try {
            look.song=wrStreamTitle(path);
            look.ok=look.songOk=look.named=true;
        } catch(const std::exception&) {}
        return look;
    }
#endif
    if(usesSplitLoader(path)) {  // its directory and its song's two small files: the names at once
        const SplitNames n=splitNames(path);
        look.ok=look.named=look.songOk=n.ok;look.split=true;look.notes=n.notes;
        look.song=n.song;look.player2=n.player2;look.stage=n.stage;look.autochart=n.autochart;
        return look;
    }
    try {
        zst::Glance glance;  // what it reads has a hash of its own: the manifest's
        PreparedGhxSource source(utf8path(path),isGhxsExtension(path)?scanLimit():residentBudget);
        // Header, footer and manifest: the page directory, tens of MB in a
        // huge chart, is checked when the chart loads.
        auto sum=ghx::Reader::summary(source.path());
        look.ok=true;look.revision=sum.revision;look.base=sum.base_revision;look.notes=sum.declared_notes;
        // The names at once from a small manifest (a paged chart's: its notes
        // elsewhere); from a big one (a GHX of before, every note in it) when asked.
        if(names||sum.manifest.size()<=(size_t(1)<<20)) {
            look.named=true;
            json::Document doc;
            if(doc.parse(sum.manifest)) {
                const auto& song=songOf(doc);
                look.song=doc.strOr(doc.get(song,"song"),doc.strOr(doc.get(song,"songName"),""));
                look.player2=doc.strOr(doc.get(song,"player2"),"");
                look.stage=doc.strOr(doc.get(song,"stage"),"");
                look.autochart=json::Document::boolean(doc.get(song,"autochart"),false);
                look.songOk=true;
            }
        }
    } catch(...) {}
    return look;
}
GhxLook ghxLook(const std::string& path,bool names) {
    static std::mutex lock;
    static std::unordered_map<std::string,std::pair<std::string,GhxLook>> seen;  // by path: its key, its look
    std::string key;
    const bool keyed=lookKey(path,key);
    if(keyed) {
        std::lock_guard<std::mutex> l(lock);
        auto it=seen.find(path);
        if(it!=seen.end() && it->second.first==key && (!names || it->second.second.named || !it->second.second.ok))
            return it->second.second;
    }
    GhxLook look=readLook(path,names);
    if(keyed) {
        std::lock_guard<std::mutex> l(lock);
        if(seen.size()>=4096)seen.clear();
        seen[path]={std::move(key),look};
    }
    return look;
}
}
bool isGhxChart(const std::string& path) {
    if(!hasGhxExtension(path))return false;
    const GhxLook look=ghxLook(path,false);
#ifdef GH_GHX_PORTABLE_READER
    // Do not hide a playable fallback chart with a file that needs paging:
    // past the resident budget, only what the run reader plays.
    return look.ok && (look.split || (look.base<6 && (look.notes<=residentBudget || look.revision<=3)));
#else
    return look.ok;
#endif
}
uint64_t ghxDeclaredNotes(const std::string& path) {
    if(!hasGhxExtension(path)||isGhxsExtension(path))return 0;
#ifdef GH_ENABLE_GHX
    // Sequential archives do not declare a total. Only an explicit count
    // request pays for checking the complete frame digest.
    if(endsWithI(path,".ghx5wr")){
        try {
            WrFrames input(path);
            if(input.frame()!='H')return 0;
            uint64_t count=0;
            bool section=false;
            for(;;){
                const char tag=input.frame();
                if(tag=='E')return count;
                if(tag=='S'){section=true;continue;}
                const size_t n=input.raw.size();
                if(tag!='N'||!section||n%18||n>8192*18||n/18>UINT64_MAX-count)return 0;
                count+=n/18;
            }
        } catch(const std::exception&){return 0;}
    }
#endif
    const GhxLook look=ghxLook(path,false);
    return look.ok?look.notes:0;
}
bool isResidentGhxAutoChart(const std::string& path) {
    if(!hasGhxExtension(path))return false;
    const GhxLook look=ghxLook(path,true);
    return look.ok && look.base<6 && look.notes<=residentBudget && look.songOk && look.autochart;
}
bool isGhxAutoChart(const std::string& path) {
    std::string chart;
    if(!hasGhxExtension(path)||!readGhxChartJson(path,chart))return false;
    try {
        json::Document doc;
        if(!doc.parse(chart))return false;
        const auto* song=doc.get(doc.root(),"song");
        return song && song->type==json::Type::Object && json::Document::boolean(doc.get(*song,"autochart"),false);
    } catch(...) {return false;}
}
ChartPeek peekGhxChart(const std::string& path) {
    ChartPeek pk;
    const GhxLook look=ghxLook(path,true);
    if(look.ok && look.songOk) {
        pk.song=look.song;pk.player2=look.player2;pk.stage=look.stage;pk.isChart=true;
    }
    return pk;
}
#ifdef GH_ENABLE_GHX
// Reuse the playback validator for editor import and conversion. Sections arrive
// before records, including empty sections at either side of a BPM boundary.
static std::string importWr(const std::string& path,StreamedNotes* sn) {
    GhxPageOptions opts;
    opts.maxNotes=residentBudget;
    std::string result="{\"song\":{";
    std::vector<std::string> sections;
    json::Document d;
    StreamedNotes unused;
    StreamedNotesBuilder builder(sn?*sn:unused);
    size_t opened=0;
    GameplayPages pages(path,opts,[&](GhxPageCursor,uint32_t section,std::string_view raw){
        auto& dst=sections.at(section);
        if(sn){
            while(opened<=section){builder.beginArray();++opened;}
            const auto note=ghx_detail::parseRecord(raw,d);
            builder.addCount(note.time,note.lane,note.length,note.type,Count(1),note.alt);
        } else {
            if(dst.back()!='[') dst+=',';
            dst.append(raw.data(),raw.size());
        }
    },[&](std::string_view raw){
        require(d.parse(std::string(raw)),"invalid WR header");
        const auto& song=songOf(d);
        bool first=true;
        for(size_t i=0;i<d.size(song);++i){
            auto key=d.keyAt(song,i);
            if(key=="notes")continue;
            member(result,key,first);
            d.dump(d.valAt(song,i),result);
        }
        member(result,"notes",first);
        result+='[';
    },[&](uint64_t,std::string_view raw){
        require(d.parse(std::string(raw)) && d.size(d.root())==1,"invalid WR section");
        std::string obj;
        d.dump(d.at(d.root(),0),obj);
        obj.pop_back();
        if(obj.size()>1)obj+=',';
        sections.push_back(obj+"\"sectionNotes\":[");
    });
    if(sn){
        while(opened<sections.size()){builder.beginArray();++opened;}
        builder.finish();
        require(sn->notes.size()==pages.notes(),"WR import count mismatch");
    }
    for(size_t i=0;i<sections.size();++i){
        if(i)result+=',';
        result+=sections[i];
        if(sn)result+="{\"__gh_stream\":"+std::to_string(i)+"}";
        result+="]}";
    }
    return result+"]}}";
}
#endif
bool readGhxChart(const std::string& path,std::string& skeleton,StreamedNotes& sn,std::string& err,bool* autoChart,bool* listed) {
    if(listed)*listed=false;
    if(usesSplitLoader(path))return readSplit(path,skeleton,sn,err,autoChart,listed);
    try {
        if(isLayeredSource(path)) {
            auto stream=vfs::openStreambuf(path);
            std::ifstream disk;
            if(!stream)disk.open(utf8path(path),std::ios::binary);
            std::istream in(stream ? stream.get() : static_cast<std::streambuf*>(disk.rdbuf()));
            auto text=layered::header(in);
            json::Document d;
            layered::check(d.parse(text));
            auto sections=d.get(layeredSongOf(d),"notes");
            auto types=d.get(d.root(),"types");
            layered::check(sections && sections->type==json::Type::Array && d.size(*sections)<=65536 &&
                           types && types->type==json::Type::Array && d.size(*types)<=255);
            for(size_t i=0;i<d.size(*sections);++i) {
                auto a=d.get(d.at(*sections,i),"sectionNotes");
                layered::check(a && a->type==json::Type::Array && d.size(*a)==1 &&
                    json::Document::num(d.get(d.at(*a,0),"__gh_stream"),-1)==double(i));
            }
            StreamedNotes loaded;
            loaded.preserveIndividualNotes=true;
            StreamedNotesBuilder builder(loaded);
            size_t opened=0;
            layered::blocks(in,d.size(*sections),[&](size_t s,double t,unsigned lane,double h,unsigned type,bool alt,const Count& copies){
                while(opened<=s){builder.beginArray();++opened;}
                layered::check(type<=d.size(*types));
                std::string name;
                if(type) {
                    auto label=d.str(d.at(*types,type-1));
                    layered::check(label.size()<=256);
                    name.assign(label);
                }
                builder.addCount(t,int(lane),h,name,copies,alt);
            });
            while(opened<d.size(*sections)){builder.beginArray();++opened;}
            builder.finish();
            skeleton=std::move(text);
            sn=std::move(loaded);
            if(autoChart)*autoChart=false;
            if(listed)*listed=true;
            return true;
        }
#ifdef GH_ENABLE_GHX
        if(endsWithI(path,".ghx5wr")){
            sn=StreamedNotes{};
            sn.preserveIndividualNotes=true;
            skeleton=importWr(path,&sn);
            if(autoChart)*autoChart=false;
            return true;
        }
#endif
        PreparedGhxSource source(utf8path(path),isGhxsExtension(path)?scanLimit():residentBudget);
        ghx::Reader reader(source.path());
        if(reader.declared_notes()>residentBudget) {
            // Run by run (issue #124): a chart listing long runs of the same
            // note, trillions of them, each block checked.
            const auto p=source.path().u8string();
            if(!readListedGhx(std::string(p.begin(),p.end()),skeleton,sn,err,autoChart,listedRuns))return false;
            if(listed)*listed=true;
            return true;
        }
        // This import path holds the playable chart in memory.
        require(reader.declared_notes()<=residentBudget,"GHX exceeds resident gameplay limit (10 million notes)");
        json::Document doc;
        require(doc.parse(reader.manifest_json()),"invalid GHX manifest");
        const auto& song=songOf(doc);
        auto sections=doc.get(song,"notes");
        require(sections && sections->type==json::Type::Array,"missing GHX sections");
        sn=StreamedNotes{};sn.preserveIndividualNotes=true;
        StreamedNotesBuilder builder(sn);
        skeleton="{\"song\":{";
        bool first=true;
        for(size_t i=0;i<doc.size(song);++i) {
            auto k=doc.keyAt(song,i);member(skeleton,k,first);
            if(k!="notes"){doc.dump(doc.valAt(song,i),skeleton);continue;}
            skeleton+='[';size_t array=0;
            for(size_t j=0;j<doc.size(*sections);++j) {
                if(j)skeleton+=',';
                const auto& section=doc.at(*sections,j);skeleton+='{';bool f=true;
                for(size_t m=0;m<doc.size(section);++m) {
                    auto name=doc.keyAt(section,m);member(skeleton,name,f);
                    if(name=="sectionNotes")skeleton+="[{\"__gh_stream\":"+std::to_string(array++)+"}]";
                    else doc.dump(doc.valAt(section,m),skeleton);
                }
                skeleton+='}';
            }
            skeleton+=']';
        }
        skeleton+="}";
        const auto* chart=doc.get(doc.root(),"chart");
        for(size_t i=0;i<doc.size(*chart);++i) {
            auto k=doc.keyAt(*chart,i);if(k=="song")continue;
            skeleton+=",";json::Document::dumpString(k,skeleton);skeleton+=":";
            doc.dump(doc.valAt(*chart,i),skeleton);
        }
        skeleton+="}";
        size_t next=0;
        auto advance=[&](size_t end) {
            while(next<end) {
                if(doc.get(doc.at(*sections,next),"sectionNotes"))builder.beginArray();
                ++next;
            }
        };
        sn.notes.reserve(static_cast<size_t>(reader.declared_notes()));
        json::Document noteDoc;
        auto count=visitAllRecords(reader,[&](const ghx::NoteRecord& record) {
            advance(size_t(record.section)+1);
            const auto note=ghx_detail::parseRecord(record.json,noteDoc);
            if(!note.type.empty())require(sn.typeIndex(note.type)!=0,"too many GHX note types");
            builder.addCount(note.time,note.lane,note.length,note.type,Count(1),note.alt);
        },residentBudget);
        advance(doc.size(*sections));builder.finish();
        require(sn.notes.size()==count && sn.rawCount==count,"GHX record count changed during import");
        if(autoChart)*autoChart=json::Document::boolean(doc.get(song,"autochart"),false);
        return true;
    } catch(const std::exception& e){err=std::string("GHX: ")+e.what();return false;}
}
bool readGhxChartJson(const std::string& path,std::string& out){
    if(isSplitGhxFile(path)){std::string err;return readSplitGhxChartJson(path,out,err);}
#ifdef GH_ENABLE_GHX
    if(endsWithI(path,".ghx5wr")){
        try{out=importWr(path,nullptr);return true;}catch(const std::exception&){return false;}
    }
#endif
    try{PreparedGhxSource source(utf8path(path),isGhxsExtension(path)?scanLimit():residentBudget);
        ghx::Reader reader(source.path());out=reader.chart_json();return true;}catch(...){return false;}
}
#else
// No GHX library in this build: split .ghx files alone (ghx_split.hpp).
bool readGhxChart(const std::string& path,std::string& skeleton,StreamedNotes& sn,std::string& err,bool* autoChart,bool* listed){
    if(listed)*listed=false;
    if(hasGhxExtension(path)&&usesSplitLoader(path))return readSplit(path,skeleton,sn,err,autoChart,listed);
    err="GHX support is disabled in this build";return false;
}
bool readGhxChartJson(const std::string& path,std::string& out){
    std::string err;return hasGhxExtension(path)&&isSplitGhxFile(path)&&readSplitGhxChartJson(path,out,err);
}
bool isGhxChart(const std::string& path){return hasGhxExtension(path)&&usesSplitLoader(path)&&splitNames(path).ok;}
bool isResidentGhxAutoChart(const std::string& path){
    if(!hasGhxExtension(path)||!usesSplitLoader(path))return false;
    const SplitNames n=splitNames(path);return n.ok&&n.notes<=kSplitEach&&n.autochart;
}
bool isGhxAutoChart(const std::string& path){
    if(!hasGhxExtension(path)||!usesSplitLoader(path))return false;
    return splitNames(path).autochart;
}
uint64_t ghxDeclaredNotes(const std::string& path){
    if(!hasGhxExtension(path)||!usesSplitLoader(path))return 0;
    return splitNames(path).notes;
}
ChartPeek peekGhxChart(const std::string& path){
    ChartPeek pk;
    if(!hasGhxExtension(path)||!usesSplitLoader(path))return pk;
    const SplitNames n=splitNames(path);
    if(n.ok){pk.song=n.song;pk.player2=n.player2;pk.stage=n.stage;pk.isChart=true;}
    return pk;
}
#endif
bool loadGhxChart(const std::string& path,const std::string& difficulty,Chart& out,std::string& err,bool extraKeys){
    std::string skeleton;StreamedNotes sn;bool autoChart=false,listed=false;
    if(!readGhxChart(path,skeleton,sn,err,&autoChart,&listed))return false;
    Chart result;
    if(!parseChartStreamed(skeleton,sn,difficulty,result,err,extraKeys || (endsWithI(path,".wr.gxt.ghx") || endsWithI(path,".ghx5wr"))))return false;
    if(listed){
        // Each run one note counting all of its records: every note there,
        // each a record of the file (WR mode counts every one).
        if(result.compressedSpam){err="GHX gameplay count mismatch";return false;}
        result.autoCharted=autoChart;out=std::move(result);return true;
    }
    const auto count=sn.notes.size();
    if(!result.preserveIndividualNotes||result.compressedSpam||result.notes.size()!=count||
       result.rawNoteCount!=Count(count)||result.playerNotes+result.opponentNotes!=Count(count)){
        err="GHX gameplay count mismatch";return false;
    }
    for(const auto& n:result.notes)if(n.count32()!=1||(n.flags&kFlagBigCount)){
        err="GHX note multiplier";return false;
    }
    result.explicitWr=(endsWithI(path,".wr.gxt.ghx") || endsWithI(path,".ghx5wr"));
    result.autoCharted=autoChart;out=std::move(result);return true;
}

namespace {
std::atomic<uint64_t> listedThreshold{kGhxMaxNotes};
thread_local GhxProgress* activeProgress=nullptr;
namespace fs=std::filesystem;
fs::path ghxPath(const std::string& s){return fs::path(std::u8string(s.begin(),s.end()));}
void progressCheck(){if(activeProgress&&activeProgress->cancel.load())throw std::runtime_error(kGhxStopped);}
#ifdef GH_ENABLE_GHX
std::string number(double n){
    require(std::isfinite(n),"nonfinite chart note");
#if defined(__APPLE__) || !defined(__cpp_lib_to_chars)
    // No floating-point to_chars in Apple's libc++ for the systems supported,
    // the Android NDK's or GCC 10's (the Windows Vista and 7 builds): the
    // same text made with printf (json::generalNumber).
    return json::generalNumber(n);
#else
    char buffer[64];auto result=std::to_chars(buffer,buffer+sizeof(buffer),n,std::chars_format::general);
    require(result.ec==std::errc{},"cannot serialize chart number");
    return std::string(buffer,result.ptr);
#endif
}
// The ordinary engine has already interpreted the notes into numeric fields.
// Reconstitute only unit records. Refuse ambiguous markers and all extras
// rather than silently dropping metadata or expanding count cells.
void stageUnitJson(const std::string& skeleton,const StreamedNotes& sn,const fs::path& source){
    require(!sn.compressedSpam&&sn.big.empty()&&!sn.notes.empty(),"grouped or empty GHX export refused");
    require(sn.rawCount==sn.notes.size(),"GHX source physical occurrence count mismatch");
    for(const auto& n:sn.notes)require(n.stack==1,"GHX export refuses grouped notes");
    require(sn.rangeStart.size()>1&&sn.rangeStart.front()==0&&sn.rangeStart.back()==sn.notes.size(),"invalid section note ranges");
    for(size_t i=1;i<sn.rangeStart.size();++i)require(sn.rangeStart[i]>=sn.rangeStart[i-1],"invalid section note order");
    json::Document d;require(d.parse(skeleton),"invalid chart skeleton");
    const auto& root=d.root();
    const auto* song=d.get(root,"song");const bool wrapped=song&&song->type==json::Type::Object;
    if(!wrapped)song=&root;
    const auto* sections=d.get(*song,"notes");
    require(sections&&sections->type==json::Type::Array,"GHX export requires Psych sections");
    std::ofstream out(source,std::ios::binary);require(bool(out),"cannot stage GHX source");
    uint64_t seen=0;size_t nextArray=0;
    auto emit=[&](std::string_view key,const json::Value& v,bool& first){
        std::string field;member(field,key,first);d.dump(v,field);out<<field;
    };
    auto writeSong=[&]{
        out<<'{';bool first=true;
        for(size_t i=0;i<d.size(*song);++i){
            const auto key=d.keyAt(*song,i);const auto& value=d.valAt(*song,i);
            if(key!="notes"){emit(key,value,first);continue;}
            std::string k;member(k,key,first);out<<k<<'[';
            for(size_t j=0;j<d.size(*sections);++j){
                if(j)out<<',';
                const auto& section=d.at(*sections,j);require(section.type==json::Type::Object,"invalid GHX section");
                out<<'{';bool sf=true;
                for(size_t m=0;m<d.size(section);++m){
                    auto name=d.keyAt(section,m);const auto& val=d.valAt(section,m);
                    if(name!="sectionNotes"){emit(name,val,sf);continue;}
                    std::string field;member(field,name,sf);out<<field<<'[';
                    require(val.type==json::Type::Array,"invalid sectionNotes");
                    if(d.size(val)){
                        require(d.size(val)==1,"GHX export refuses unclassified section elements");
                        const auto* marker=d.get(d.at(val,0),"__gh_stream");
                        require(marker&&marker->type==json::Type::Number&&marker->num==double(nextArray)&&
                                nextArray+1<sn.rangeStart.size(),"invalid GHX section marker");
                        const auto end=sn.rangeStart[nextArray+1],begin=sn.rangeStart[nextArray++];
                        for(uint64_t row=begin;row<end;++row){
                            progressCheck();const auto& n=sn.notes[size_t(row)];
                            if(row!=begin)out<<',';
                            out<<'['<<number(n.time)<<','<<n.noteData()<<','<<number(n.length);
                            if(n.typeIdx()){
                                require(n.typeIdx()<=sn.types.size()&&!n.alt(),"invalid GHX note type");
                                std::string type;json::Document::dumpString(sn.types[n.typeIdx()-1],type);out<<','<<type;
                            }else if(n.alt())out<<",true";
                            out<<']';++seen;
                            if(activeProgress&&!(seen&1023))activeProgress->written=seen;
                        }
                    }
                    out<<']';
                }
                out<<'}';
            }
            out<<']';
        }
        out<<'}';
    };
    out<<'{';bool first=true;
    if(wrapped){
        for(size_t i=0;i<d.size(root);++i){
            auto key=d.keyAt(root,i);
            if(key=="song"){std::string field;member(field,key,first);out<<field;writeSong();}
            else emit(key,d.valAt(root,i),first);
        }
    }else{out<<"\"song\":";writeSong();}
    out<<'}';out.close();require(bool(out),"GHX staging write failed");
    require(nextArray+1==sn.rangeStart.size()&&seen==sn.notes.size(),"GHX source section count mismatch");
}
#endif
}
void setGhxListedPast(uint64_t n){listedThreshold=n?n:kGhxMaxNotes;}
uint64_t ghxListedPast(){return listedThreshold.load();}
void setGhxProgress(GhxProgress* p){activeProgress=p;}
GhxProgress* ghxActiveProgress(){return activeProgress;}
void ghxProgressStart(uint64_t total){
    if(GhxProgress* p=activeProgress){p->written=0;p->total=std::max<uint64_t>(1,total);p->phase=GhxExportPhase::writing;}
}
bool ghxProgressWritten(uint64_t notes){
    GhxProgress* p=activeProgress;
    if(!p)return true;
    p->written.fetch_add(notes,std::memory_order_relaxed);
    return !p->cancel.load(std::memory_order_relaxed);
}
std::string ghxProgressText(const GhxProgress& p){
    if(p.cancel.load())return "Stopping...";
    const auto phase=p.phase.load();
    if(phase==GhxExportPhase::hashing)return "Checking source";
    if(phase==GhxExportPhase::publishing)return "Publishing";
    if(phase==GhxExportPhase::complete)return "Saved";
    const auto total=p.total.load(),done=p.written.load();
    if(phase==GhxExportPhase::packing)
        return total?"Packing "+std::to_string(int(std::min<double>(100.0,double(done)*100.0/double(total))))+"%":std::string("Packing");
    const char* stage=phase==GhxExportPhase::writing?"Writing":phase==GhxExportPhase::verifying?"Verifying":"Preparing";
    return std::string(stage)+" "+std::to_string(done)+(total?" / "+std::to_string(total):"")+" notes";
}
Count streamedTotal(const StreamedNotes& sn){
    // The stack bytes in a machine word (255 a note at most: no overflow
    // before 2^56 notes), each note past them (stack 0) by its count.
    uint64_t small=0,zeros=0;
    for(const StreamedNote& n:sn.notes){small+=n.stack;zeros+=n.stack==0;}
    Count total(small);
    for(const auto& [i,v]:sn.big)
        if(i<sn.notes.size()&&sn.notes[size_t(i)].stack==0&&v<sn.bigValues.size()&&zeros){total+=sn.bigValues[v];--zeros;}
    return total+Count(zeros);  // a stack 0 with no count of its own counts one (countAt)
}
std::string ghcBeside(const std::string& path){auto p=ghxPath(path);p.replace_extension(".ghc");auto q=p.u8string();return std::string(q.begin(),q.end());}
std::string ghxBytesText(uint64_t bytes){return ghxSizeText(double(bytes));}
bool packGhxFile(const std::string& in,const std::string& out,std::string& err){
    GhxProgress* p=activeProgress;
    if(p){p->phase=GhxExportPhase::packing;p->written=0;p->total=0;}
    std::string why;
    const bool ok=zst::packFile(in,out,why,[p](uint64_t done,uint64_t total){
        if(!p)return true;
        p->total=total;p->written=done;return !p->cancel.load();
    });
    if(!ok)err=why=="stopped"?std::string(kGhxStopped):why;
    else if(p)p->phase=GhxExportPhase::complete;
    return ok;
}
OwnChartPlan planOwnChart(const std::string& path,const StreamedNotes& sn){
    OwnChartPlan plan;plan.total=streamedTotal(sn);plan.pastBillion=plan.total>Count(ghxListedPast());
    if(!plan.pastBillion||ghxLayout()==GhxLayout::Split)return plan;  // split: the disk checked as it is written
    // Every note listed all the same (issue #124), when it can be.
    double need=0;
    plan.tooBig=!planListedGhx(path,sn,plan.total,plan.blockTarget,need,plan.whyTooBig);
    plan.estimate=uint64_t(std::min(need,1.8e19));
    return plan;
}
#ifdef GH_ENABLE_GHX
namespace {
// The verified exports publish to a fresh name only, never over a file. The
// game saves over its own chart (the chart editor, the converter): written
// and checked under a fresh name beside it, then moved in place.
void publishOver(const std::string& path,const std::function<void(const fs::path&)>& exportTo,GhxWriteStats* stats=nullptr){
    const fs::path dest=ghxPath(path);
    std::error_code ec;
    if(zst::isPackedChart(path)){
        // x.ghx.zst (2.9.1): the .ghx written and checked beside it, then
        // packed into place (zst::Packer) and the .ghx removed.
        fs::path fresh;
        for(int k=0;;++k){
            require(k<1000,"no fresh name beside the chart");
            fresh=dest;fresh+=".unpacked"+std::to_string(k);
            if(!fs::exists(fs::symlink_status(fresh,ec)))break;
        }
        try{exportTo(fresh);}catch(...){fs::remove(fresh,ec);throw;}
        const auto u=fresh.u8string();
        std::string perr;
        GhxProgress* p=activeProgress;
        if(p){p->phase=GhxExportPhase::packing;p->written=0;p->total=0;}
        const bool ok=zst::packFile(std::string(u.begin(),u.end()),path,perr,[p](uint64_t done,uint64_t total){
            if(!p)return true;
            p->total=total;p->written=done;return !p->cancel.load();
        });
        fs::remove(fresh,ec);
        if(!ok)throw std::runtime_error(perr=="stopped"?std::string(kGhxStopped):"cannot pack "+path+": "+perr);
        if(stats){std::error_code sz;stats->bytes=uint64_t(fs::file_size(dest,sz));}  // what it takes on the disk, packed
        return;
    }
    if(!fs::exists(fs::symlink_status(dest,ec))){exportTo(dest);return;}
    fs::path fresh;
    for(int k=0;;++k){
        require(k<1000,"no fresh name beside the chart");
        fresh=dest;fresh+=".part"+std::to_string(k);
        if(!fs::exists(fs::symlink_status(fresh,ec)))break;
    }
    try{exportTo(fresh);}catch(...){fs::remove(fresh,ec);throw;}
    fs::rename(fresh,dest,ec);
    if(ec){  // Windows does not rename over a file: the old chart goes first
        std::error_code rm;fs::remove(dest,rm);ec.clear();fs::rename(fresh,dest,ec);
    }
    if(ec){fs::remove(fresh,ec);throw std::runtime_error("cannot replace "+path);}
}
}
bool writePhysicalGhx(const std::string& source,const std::string& path,PhysicalImport stage,std::string& err,GhxWriteStats* stats){
    try {
        std::string input=source;
        int part=0;
        if(stage==stageThrNotes)thrChartPath(source,input,part);
        publishOver(path,[&](const fs::path& to){
            exportPhysicalGhx(ghxPath(input),to,[&](PhysicalGhx& sink){
                std::string why;
                if(!stage(source,sink,why))throw std::runtime_error(why);
            },activeProgress,stats);
        },stats);
        return true;
    }catch(const std::exception& e){err=e.what();return false;}
}
#endif
bool writeExplicitJsonGhx(const std::string& source,const std::string& path,std::string& err,GhxWriteStats* stats){
#ifdef GH_ENABLE_GHX
    try{
        publishOver(path,[&](const fs::path& to){
            const uint64_t count=exportExplicitGhx(ghxPath(source),to,{},activeProgress,stats);
            // Every record played by the game, or no file: one its reader
            // turns away (a field it does not know) would be a chart that
            // does not load once its JSON is deleted (issue #187).
            GhxProgress* p=activeProgress;
            if(p){p->phase=GhxExportPhase::verifying;p->written=0;p->total=count;}
            try{
                ghx::Reader reader(to);json::Document doc;uint64_t seen=0;
                visitAllRecords(reader,[&](const ghx::NoteRecord& r){
                    (void)ghx_detail::parseRecord(r.json,doc);
                    if(!(++seen&4095)){progressCheck();if(p)p->written=seen;}
                },count);
            }catch(...){std::error_code ec;fs::remove(to,ec);throw;}
            if(p)p->phase=GhxExportPhase::complete;
        },stats);
        return true;
    }catch(const std::exception& e){err=e.what();return false;}
#else
    (void)source;(void)path;(void)stats;err="GHX support is disabled in this build";return false;
#endif
}
namespace {
// Whether the verified writer takes these notes as they are: each a note of
// its own (no stack, no count chart's cell), a Psych chart's sections each
// holding its marker alone, and at least one note. Anything else is written
// with every note listed (ghx_listed.hpp).
bool unitStageable(const std::string& skeleton,const StreamedNotes& sn){
    if(sn.compressedSpam||!sn.big.empty()||sn.notes.empty()||sn.rawCount!=sn.notes.size())return false;
    for(const auto& n:sn.notes)if(n.stack!=1||(n.typeIdx()&&(n.alt()||n.typeIdx()>sn.types.size())))return false;
    json::Document d;
    if(!d.parse(skeleton))return false;
    const json::Value* song=d.get(d.root(),"song");
    if(!song||song->type!=json::Type::Object)song=&d.root();
    const json::Value* sections=d.get(*song,"notes");
    if(!sections||sections->type!=json::Type::Array)return false;
    size_t arrays=0;
    for(size_t j=0;j<d.size(*sections);++j){
        const json::Value& section=d.at(*sections,j);
        if(section.type!=json::Type::Object)return false;
        const json::Value* notes=d.get(section,"sectionNotes");
        if(!notes)continue;
        if(notes->type!=json::Type::Array||d.size(*notes)>1)return false;
        if(d.size(*notes)){
            const json::Value* marker=d.get(d.at(*notes,0),"__gh_stream");
            if(!marker||marker->type!=json::Type::Number||marker->num!=double(arrays++))return false;
        }
    }
    return arrays+1==sn.rangeStart.size();
}
}
bool writeGhx(const std::string& path,const std::string& skeleton,const StreamedNotes& sn,std::string& err,GhxWriteStats* stats,bool countEachOnce){
    // Each stack once would leave notes out: no file the game writes does.
    if(countEachOnce){err="GHX refuses count expansion or count reduction";return false;}
    // Options > GHX layout (3.0.5): the notes in a file of their own, a record each.
    if(ghxLayout()==GhxLayout::Split)return writeSplitGhx(path,skeleton,sn,err,stats);
#ifdef GH_ENABLE_GHX
    if(sn.notes.size()<=ghxListedPast()&&unitStageable(skeleton,sn)){
        try{
            publishOver(path,[&](const fs::path& to){
                exportGeneratedGhx(to,sn.notes.size(),[&](const fs::path& source){
                    stageUnitJson(skeleton,sn,source);
                },activeProgress,stats);
            },stats);
            if(stats){stats->total=Count(uint64_t(sn.notes.size()));stats->notes=sn.notes.size();}
            return true;
        }catch(const std::exception& e){err=e.what();return false;}
    }
#endif
    // Notes counting more, listed one by one (2.9.0), up to ghxListedPast().
    return writeListedGhx(path,skeleton,sn,err,stats,false);
}
bool writeChartAsGhx(const std::string& path,const Chart& chart,std::string& err,GhxWriteStats* stats,bool once){
    std::string skeleton;StreamedNotes sn;
    // An AutoChart chart keeps its mark ("autochart": true).
    return chartAsStreamed(chart,skeleton,sn,err,true)&&writeGhx(path,skeleton,sn,err,stats,once);
}
bool writeOwnChart(const std::string& path,const std::string& skeleton,const StreamedNotes& sn,std::string& saved,std::string& err,GhxWriteStats* stats){
    saved=path;
    if(ghxLayout()==GhxLayout::Split)return writeSplitGhx(path,skeleton,sn,err,stats);  // any number of notes, a record each
    if(!(streamedTotal(sn)>Count(ghxListedPast())))return writeGhx(path,skeleton,sn,err,stats);
    // Past a billion (issue #124): every note listed all the same, whatever
    // the file's size and their number (2.9.1: past 2^64 too) - when the disk
    // holds it, and a file can be that big. Else nothing is written: err says
    // why.
    return writeListedGhx(path,skeleton,sn,err,stats,true);
}
bool writeChartAsOwn(const std::string& path,const Chart& chart,std::string& saved,std::string& err,GhxWriteStats* stats){
    std::string skeleton;StreamedNotes sn;
    return chartAsStreamed(chart,skeleton,sn,err,true)&&writeOwnChart(path,skeleton,sn,saved,err,stats);
}
bool writeOwnGhc(const std::string& path,const std::string& skeleton,const StreamedNotes& sn,std::string& err,GhxWriteStats* stats){
    GhxWriteStats st;st.total=streamedTotal(sn);st.asGhc=true;
    const bool ok=writeBinaryChart(path,skeleton,sn,3,err);
    if(ok){st.notes=st.total.sat64();st.bytes=fileSize(path);}  // every one listed (2.9.0)
    if(stats)*stats=st;return ok;
}
bool writeChartAsOwnGhc(const std::string& path,const Chart& chart,std::string& err,GhxWriteStats* stats){
    std::string skeleton;StreamedNotes sn;return chartAsStreamed(chart,skeleton,sn,err)&&writeOwnGhc(path,skeleton,sn,err,stats);
}
bool isLegacyOwnChart(const std::string& path){return isBinaryChart(path)||isBigitChart(path)||countChartKind(path)==CountChartKind::Ghn;}
bool convertLegacyToGhx(const std::string& path,std::string& saved,std::string& err,GhxWriteStats* stats,bool countEachOnce){
    if(countEachOnce){err="GHX refuses count expansion or count reduction";return false;}
    auto out=ghxPath(path);out.replace_extension(kGhxExt);
    const auto u=out.u8string();
    const std::string ghx(u.begin(),u.end());
    std::string skeleton;StreamedNotes sn;
    if(isBinaryChart(path)||isBigitChart(path)){
        const bool read=isBinaryChart(path)?readBinaryChart(path,skeleton,sn,err):readBigitChart(path,skeleton,sn,err);
        return read&&writeOwnChart(ghx,skeleton,sn,saved,err,stats);
    }
    Chart chart;
    return loadChartFile(path,"",chart,err)&&writeChartAsOwn(ghx,chart,saved,err,stats);
}

}
