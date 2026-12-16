#include "ghx_chart.hpp"
#include <algorithm>
#include <cctype>
#include <atomic>
#include <filesystem>
#include <stdexcept>
#include "chart_binary.hpp"
#include "bigit_chart.hpp"
#include "count_charts.hpp"
#ifdef GH_ENABLE_GHX
#include "ghx/reader.hpp"
#include "ghx/writer.hpp"
#include "ghx_pages.hpp"
#include "sha256.hpp"
#include <charconv>
#include <locale>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <random>
#include "json.hpp"
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#endif

namespace gh {
bool hasGhxExtension(const std::string& path) {
    if(path.size()<4)return false;
    auto ext=path.substr(path.size()-4);
    for(char& c:ext)c=char(std::tolower(static_cast<unsigned char>(c)));
    return ext==".ghx";
}
#ifdef GH_ENABLE_GHX
namespace {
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
void member(std::string& out,std::string_view name,bool& first) {
    if(!first)out+=',';
    first=false;json::Document::dumpString(name,out);out+=':';
}
}
bool isGhxChart(const std::string& path) {
    if(!hasGhxExtension(path))return false;
    try{ghx::Reader reader(utf8path(path));return true;}catch(...){return false;}
}
ChartPeek peekGhxChart(const std::string& path) {
    ChartPeek pk;
    try {
        ghx::Reader reader(utf8path(path));json::Document doc;
        require(doc.parse(reader.manifest_json()),"invalid GHX manifest");
        const auto& song=songOf(doc);
        pk.song=doc.strOr(doc.get(song,"song"),doc.strOr(doc.get(song,"songName"),""));
        pk.player2=doc.strOr(doc.get(song,"player2"),"");
        pk.stage=doc.strOr(doc.get(song,"stage"),"");pk.isChart=true;
    } catch(...) {}
    return pk;
}
bool readGhxChart(const std::string& path,std::string& skeleton,StreamedNotes& sn,std::string& err,bool* autoChart) {
    try {
        ghx::Reader reader(utf8path(path));
        require(reader.base_revision()<6,"section-paged GHX resident import not yet supported");
        // Current gameplay is resident. A strict budget prevents enormous allocations.
        constexpr uint64_t budget=10000000;
        require(reader.declared_notes()<=budget,"GHX exceeds experimental resident gameplay limit (10 million notes)");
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
        auto count=reader.visit_all([&](const ghx::NoteRecord& record) {
            advance(size_t(record.section)+1);
            json::Document note;
            require(note.parse(record.json),"invalid GHX note JSON");
            const auto& n=note.root();
            require(n.type==json::Type::Array && note.size(n)>=3 && note.size(n)<=4,
                    "unsupported GHX note fields (gameplay supports three or four)");
            double time=note.at(n,0).num,lane=note.at(n,1).num,length=note.at(n,2).num;
            require(std::isfinite(time) && std::isfinite(lane) && lane>=0 && lane<kNoteDataValues &&
                    std::floor(lane)==lane && std::isfinite(length) && length>=0 &&
                    length<=std::numeric_limits<float>::max(),"GHX note outside engine gameplay numeric range");
            require(length==0 || float(length)>0,"GHX sustain below gameplay float range");
            std::string type;bool alt=false;
            if(note.size(n)==4) {
                const auto& t=note.at(n,3);
                if(t.type==json::Type::String)type=note.str(t);
                else if(t.type==json::Type::Bool)alt=t.b;
                else require(t.type==json::Type::Null,"unsupported GHX note type");
            }
            if(!type.empty())require(sn.typeIndex(type)!=0,"too many GHX note types");
            builder.addCount(time,int(lane),length,type,Count(1),alt);
        },budget);
        advance(doc.size(*sections));builder.finish();
        require(sn.notes.size()==count && sn.rawCount==count,"GHX record count changed during import");
        if(autoChart){
            const auto* flag=doc.get(song,"autochart");
            *autoChart=flag&&flag->type==json::Type::Bool&&flag->b;
        }
        return true;
    } catch(const std::exception& e){err=std::string("GHX: ")+e.what();return false;}
}
bool readGhxChartJson(const std::string& path,std::string& out){
    try{ghx::Reader reader(utf8path(path));out=reader.chart_json();return true;}catch(...){return false;}
}
bool loadGhxChart(const std::string& path,const std::string& difficulty,Chart& out,std::string& err,bool extraKeys){
    std::string skeleton;StreamedNotes sn;bool autoChart=false;
    if(!readGhxChart(path,skeleton,sn,err,&autoChart))return false;
    Chart result;
    if(!parseChartStreamed(skeleton,sn,difficulty,result,err,extraKeys))return false;
    const auto count=sn.notes.size();
    if(!result.preserveIndividualNotes||result.compressedSpam||result.notes.size()!=count||
       result.rawNoteCount!=Count(count)||result.playerNotes+result.opponentNotes!=Count(count)){
        err="GHX gameplay count mismatch";return false;
    }
    for(const auto& n:result.notes)if(n.count32()!=1||(n.flags&kFlagBigCount)){
        err="GHX note multiplier";return false;
    }
    result.autoCharted=autoChart;out=std::move(result);return true;
}
#else
bool readGhxChart(const std::string&,std::string&,StreamedNotes&,std::string& err,bool*){err="GHX support is disabled in this build";return false;}
bool readGhxChartJson(const std::string&,std::string&){return false;}
bool isGhxChart(const std::string&){return false;}
ChartPeek peekGhxChart(const std::string&){return {};}
bool loadGhxChart(const std::string&,const std::string&,Chart&,std::string& err,bool) {
    err="GHX support is disabled in this build (GH_ENABLE_GHX)";return false;
}
#endif
namespace {
std::atomic<uint64_t> listedThreshold{kGhxMaxNotes};
thread_local GhxProgress* activeProgress=nullptr;
namespace fs=std::filesystem;
fs::path ghxPath(const std::string& s){return fs::path(std::u8string(s.begin(),s.end()));}
void progressCheck(){if(activeProgress&&activeProgress->cancel.load())throw std::runtime_error(kGhxStopped);}
#ifdef GH_ENABLE_GHX
struct ExportTemp {
    fs::path path;
    explicit ExportTemp(const fs::path& destination){
        auto parent=destination.has_parent_path()?destination.parent_path():fs::path(".");
        std::error_code ec;
        const auto free=fs::space(parent,ec);
        require(!ec&&free.available>=1u<<20,"insufficient GHX destination free space");
        require(!fs::exists(fs::symlink_status(destination)),"GHX destination already exists");
        std::random_device random;
        for(int i=0;i<64;++i){
            auto p=parent/(".ghx-export-"+std::to_string(random())+"-"+std::to_string(random()));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("cannot create GHX export directory");
    }
    ~ExportTemp(){std::error_code ec;if(!path.empty())fs::remove_all(path,ec);}
};
void packExplicit(const fs::path& source,const fs::path& dest,const fs::path& work,GhxWriteStats& stats,uint64_t expected=0){
    progressCheck();
    const auto admission=ghxDesktopAdmission();
    ghx::WriterOptions options;options.indexed=true;options.page_rows=32;options.compact_blocks=true;
    options.max_notes=admission.maxNotes;options.workers=admission.workers;
    const auto candidate=work/"candidate.ghx";
    const auto sourceU8=source.u8string();
    const std::string sourcePath(sourceU8.begin(),sourceU8.end());
    std::string before,after;
    require(sha256File(sourcePath,before),"cannot hash GHX source");
    auto count=ghx::pack_json(source,candidate,options,admission.indexBytes,admission.cacheBytes);
    require(sha256File(sourcePath,after)&&after==before,"GHX source changed during export");
    require(count>0&&(!expected||count==expected),"GHX explicit record count mismatch");
    ghx::Reader reader(candidate);stats.notes=count;stats.total=Count(count);
    stats.blocks=reader.blocks();stats.bytes=fs::file_size(candidate);
    progressCheck();fs::create_hard_link(candidate,dest);
    if(activeProgress){activeProgress->total=count;activeProgress->written=count;}
}
std::string number(double n){
    require(std::isfinite(n),"nonfinite chart note");
#ifdef __APPLE__
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(std::numeric_limits<double>::max_digits10) << n;
    require(bool(stream),"cannot serialize chart number");
    return stream.str();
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
Count streamedTotal(const StreamedNotes& sn){Count total(0);for(size_t i=0;i<sn.notes.size();++i)total+=sn.countAt(i);return total;}
std::string ghcBeside(const std::string& path){auto p=ghxPath(path);p.replace_extension(".ghc");auto q=p.u8string();return std::string(q.begin(),q.end());}
std::string ghxBytesText(uint64_t bytes){return std::to_string(bytes)+" bytes";}
OwnChartPlan planOwnChart(const std::string&,const StreamedNotes& sn){
    OwnChartPlan plan;plan.total=streamedTotal(sn);plan.pastBillion=plan.total>Count(ghxListedPast());
    // Strict GHX never silently falls back to GHC or expands counts.
    return plan;
}
bool writeExplicitJsonGhx(const std::string& source,const std::string& path,std::string& err,GhxWriteStats* stats){
#ifdef GH_ENABLE_GHX
    try{
        const auto src=ghxPath(source),dst=ghxPath(path);
        require(fs::is_regular_file(src),"GHX requires a physical JSON source");
        ExportTemp temp(dst);GhxWriteStats result;
        packExplicit(src,dst,temp.path,result);
        if(stats)*stats=result;
        return true;
    }catch(const std::exception& e){err=e.what();return false;}
#else
    (void)source;(void)path;(void)stats;err="GHX support is disabled in this build";return false;
#endif
}
bool writeGhx(const std::string& path,const std::string& skeleton,const StreamedNotes& sn,std::string& err,GhxWriteStats* stats,bool countEachOnce){
    if(countEachOnce){err="GHX refuses count expansion or count reduction";return false;}
#ifdef GH_ENABLE_GHX
    try{
        progressCheck();const auto dst=ghxPath(path);ExportTemp temp(dst);
        if(activeProgress){activeProgress->written=0;activeProgress->total=sn.notes.size();}
        const auto source=temp.path/"source.json";
        stageUnitJson(skeleton,sn,source);
        GhxWriteStats result;packExplicit(source,dst,temp.path,result,sn.notes.size());
        if(stats)*stats=result;return true;
    }catch(const std::exception& e){err=e.what();return false;}
#else
    (void)path;(void)skeleton;(void)sn;(void)stats;err="GHX support is disabled in this build";return false;
#endif
}
bool writeChartAsGhx(const std::string& path,const Chart& chart,std::string& err,GhxWriteStats* stats,bool once){
    if(chart.autoCharted||chart.compressedSpam||wrModeRefusal(chart)!=WrRefusal::kWrPlayable){
        err="strict GHX refuses AutoChart, compressed spam and multipliers";return false;
    }
    for(const auto& n:chart.notes)if(n.count32()!=1||(n.flags&kFlagBigCount)){err="GHX export requires unit records";return false;}
    std::string skeleton;StreamedNotes sn;
    return chartAsStreamed(chart,skeleton,sn,err)&&writeGhx(path,skeleton,sn,err,stats,once);
}
bool writeOwnChart(const std::string& path,const std::string& skeleton,const StreamedNotes& sn,std::string& saved,std::string& err,GhxWriteStats* stats){
    if(!writeGhx(path,skeleton,sn,err,stats))return false;saved=path;return true;
}
bool writeChartAsOwn(const std::string& path,const Chart& chart,std::string& saved,std::string& err,GhxWriteStats* stats){
    if(!writeChartAsGhx(path,chart,err,stats))return false;saved=path;return true;
}
bool writeOwnGhc(const std::string& path,const std::string& skeleton,const StreamedNotes& sn,std::string& err,GhxWriteStats* stats){
    GhxWriteStats st;st.total=streamedTotal(sn);st.notes=sn.notes.size();st.asGhc=true;
    const bool ok=writeBinaryChart(path,skeleton,sn,3,err,st.total>Count(kGhxMaxNotes));
    if(ok)st.bytes=fileSize(path);if(stats)*stats=st;return ok;
}
bool writeChartAsOwnGhc(const std::string& path,const Chart& chart,std::string& err,GhxWriteStats* stats){
    std::string skeleton;StreamedNotes sn;return chartAsStreamed(chart,skeleton,sn,err)&&writeOwnGhc(path,skeleton,sn,err,stats);
}
bool isLegacyOwnChart(const std::string& path){return isBinaryChart(path)||isBigitChart(path)||countChartKind(path)==CountChartKind::Ghn;}
bool convertLegacyToGhx(const std::string&,std::string&,std::string& err,GhxWriteStats*,bool){
    err="automatic legacy migration disabled: use an explicit individual-note JSON source";return false;
}

}
