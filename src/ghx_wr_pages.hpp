#pragma once
#include "ghx_wr_fields.hpp"
#include "ghx_page_index.hpp"
#include "ghx_pages.hpp"
#include "common.hpp"
#include "sha256.hpp"
#include "zst_file.hpp"
#include "vfs.hpp"
// External GXT builds already include system zlib. Use only mz_* here.
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "miniz.h"
#include <cstring>
#include <sstream>
#include <iomanip>
#include <locale>

namespace gh {
class WrFrames {
    zst::ChartBytes input;
    uint64_t size=0, pos=0;
    static uint32_t le(const unsigned char* b) {
        return b[0]|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);
    }
    void read(void* buf,size_t n) {
        check(pos<=size && n<=size-pos && input.read(buf,n));
        pos+=n;
    }
public:
    static void check(bool ok) { if(!ok) throw std::runtime_error("invalid GHX5WR stream"); }
    Sha256 hash;
    std::string raw;
    explicit WrFrames(const std::string& path) {
        std::string err;
        check(vfs::fileSize(path,size) && input.open(path,err));
        char magic[8]; read(magic,8);
        check(!std::memcmp(magic,"GHX5WR01",8));
        hash.update(magic,8);
    }
    uint64_t offset() const { return pos; }
    void seek(uint64_t p) { check(p<size && input.seek(p)); pos=p; }
    char frame(bool verify=true) {
        unsigned char h[9]; read(h,9);
        auto n=le(h+1), packed=le(h+5);
        if(h[0]=='E'){
            check(verify && !n && !packed);
            std::array<unsigned char,32> expected{};
            read(expected.data(),32);
            check(pos==size && hash.finish()==expected);
            return 'E';
        }
        check(n && n<=1048576 && packed && packed<=1049600);
        std::vector<unsigned char> data(packed);
        read(data.data(),packed);
        raw.resize(n+1);
        mz_stream z{};
        z.next_in=data.data(); z.avail_in=packed;
        z.next_out=reinterpret_cast<unsigned char*>(raw.data()); z.avail_out=n+1;
        check(mz_inflateInit(&z)==MZ_OK);
        int status=mz_inflate(&z,MZ_FINISH);
        mz_inflateEnd(&z);
        check(status==MZ_STREAM_END && z.total_in==packed && z.total_out==n);
        raw.resize(n);
        if(verify){hash.update(h,9);hash.update(raw.data(),n);}
        return char(h[0]);
    }
};

inline std::string wrStreamTitle(const std::string& path) {
    WrFrames f(path);
    json::Document d;
    WrFrames::check(f.frame()=='H' && d.parse(f.raw));
    uint64_t keys=4;
    ghx_trial::validate_fields(d,d.root(),false,keys);
    return std::string(d.strOr(d.get(d.root(),"song"),""));
}

// Keep the ordinary source intact. WR cursors address compressed frames
// in the original file. Only their offsets and sections enter the index.
class GameplayPages {
    struct Frame {uint64_t offset; uint32_t section, rows;};
    std::unique_ptr<GhxPageSource> standard;
    std::unique_ptr<WrFrames> stream;
    GhxPageIndex<Frame> index;
    GhxPageCursor cur{};
    uint64_t count=0, keys=4;
    size_t cached=SIZE_MAX;
    GhxPageStats counters{};
    static void check(bool ok){WrFrames::check(ok);}
    static double number(const unsigned char* p) {
        uint64_t bits=0;
        for(unsigned j=0;j<8;++j) bits|=uint64_t(p[j])<<(8*j);
        double value;
        std::memcpy(&value,&bits,8);
        return value;
    }
    std::string record(size_t block,uint64_t row) {
        const auto info=index.at(block);
        check(row<info.rows);
        if(cached!=block){
            stream->seek(info.offset);
            check(stream->frame(false)=='N' && stream->raw.size()==18*info.rows);
            cached=block;
            ++counters.decodedBlocks;
        }
        auto p=reinterpret_cast<const unsigned char*>(stream->raw.data())+18*row;
        double t=number(p), d=number(p+10);
        unsigned lane=p[8]+256u*p[9];
        check(std::isfinite(t)&&t>=0 && lane<2*keys && std::isfinite(d)&&d>=0 &&
              d<=std::numeric_limits<float>::max() && double(float(d))==d);
        std::ostringstream s;
        s.imbue(std::locale::classic());
        s<<std::setprecision(17)<<'['<<t<<','<<lane<<','<<d<<']';
        return s.str();
    }
public:
    GameplayPages(const std::string& path,GhxPageOptions opts,const GhxAdmissionVisitor& visit,
                  const GhxMetadataVisitor& meta,const GhxSectionPageVisitor& sections)
        :index(opts.indexBytes) {
        if(!endsWithI(path,".ghx5wr")){
            standard=std::make_unique<GhxPageSource>(path,opts,visit,meta,sections);
            return;
        }
        stream=std::make_unique<WrFrames>(path);
        json::Document song;
        check(stream->frame()=='H' && song.parse(stream->raw));
        ghx_trial::validate_fields(song,song.root(),false,keys);
        std::string header;
        song.dump(song.root(),header);
        header.pop_back();
        if(!song.get(song.root(),"keyCount")) header+=",\"keyCount\":4";
        header+=",\"notes\":[]}";
        GhxPageIndex<uint64_t> sec(opts.indexBytes);
        for(;;){
            auto offset=stream->offset();
            char tag=stream->frame();
            if(tag=='E')break;
            if(tag=='S'){
                check(sec.size()<UINT32_MAX);
                sec.append(offset);
            } else {
                size_t bytes=stream->raw.size();
                check(tag=='N' && sec.size() && bytes%18==0 && bytes<=8192*18 && index.size()<SIZE_MAX);
                uint32_t rows=uint32_t(bytes/18);
                check(rows<=opts.maxNotes-count);
                index.append({offset,uint32_t(sec.size()-1),rows});
                count+=rows;
            }
        }
        check(count>0);
        sec.seal(); index.seal();
        meta("{\"section_count\":"+std::to_string(sec.size())+",\"chart\":{\"song\":"+header+"}}");
        for(uint64_t i=0;i<sec.size();++i){
            stream->seek(sec.at(i));
            json::Document doc;
            check(stream->frame(false)=='S' && doc.parse(stream->raw));
            ghx_trial::validate_fields(doc,doc.root(),true,keys);
            sections(i,"["+stream->raw+"]");
        }
        for(size_t b=0;b<index.size();++b){
            auto info=index.at(b);
            for(unsigned r=0;r<info.rows;++r) visit({b,r,false,0},info.section,record(b,r));
        }
    }
    uint64_t notes() const {return standard?standard->notes():count;}
    void reset(const char* a,const char* b){if(standard)standard->reset(a,b);else cur={};}
    void clearCache(){if(standard)standard->clearCache();else cached=SIZE_MAX;}
    GhxPageCursor cursor() const {return standard?standard->cursor():cur;}
    void resume(GhxPageCursor c){if(standard)standard->resume(c);else cur=c;}
    GhxPageStats stats()const{return standard?standard->stats():counters;}
    GhxPage next(size_t rows){
        if(standard)return standard->next(rows);
        GhxPage page;
        auto c=cur;
        while(c.block<index.size() && page.records.size()<rows){
            auto info=index.at(c.block);
            auto text=record(c.block,c.row);
            if(page.rawBytes+8+text.size()>(8u<<20))break;
            page.rawBytes+=8+text.size();
            page.records.push_back({c.block,c.row,info.section,std::move(text)});
            if(++c.row==info.rows){++c.block;c.row=0;}
        }
        page.done=c.done=c.block==index.size();
        cur=c;
        return page;
    }
};
}
