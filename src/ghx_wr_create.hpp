#pragma once
#include "ghx_wr_pages.hpp"
#include <fstream>
#include <filesystem>
#include <cstdio>

namespace gh {
inline void wrLittle(std::string& bytes,uint64_t n,unsigned size) {
    for(unsigned i=0;i<size;++i) bytes.push_back(char((n>>(8*i))&255));
}

inline void createWr(std::istream& source,std::ostream& out) {
    Sha256 hash;
    auto put=[&](const std::string& s){
        out.write(s.data(),s.size());
        hash.update(s.data(),s.size());
    };
    put("GHX5WR01");
    auto frame=[&](char tag,const std::string& data){
        mz_ulong n=mz_compressBound(mz_ulong(data.size()));
        std::vector<unsigned char> packed(n);
        WrFrames::check(mz_compress2(packed.data(),&n,reinterpret_cast<const unsigned char*>(data.data()),
                                    mz_ulong(data.size()),9)==MZ_OK && n<=1049600);
        std::string header(1,tag);
        wrLittle(header,data.size(),4);
        wrLittle(header,n,4);
        put(header);
        hash.update(data.data(),data.size());
        out.write(reinterpret_cast<const char*>(packed.data()),n);
    };
    std::string line,rows;
    auto flush=[&]{if(!rows.empty()){frame('N',rows);rows.clear();}};
    bool song=false,section=false;
    double last=-1;
    uint64_t keys=4;
    std::vector<char> buf(1048577);
    while(source.getline(buf.data(),buf.size())){
        line.assign(buf.data(),size_t(source.gcount())-(source.eof()?0:1));
        json::Document d;
        WrFrames::check(d.parse(line));
        const auto& v=d.root();
        if(v.type==json::Type::Object){
            flush();
            section=song;
            ghx_trial::validate_fields(d,v,section,keys);
            std::string clean;
            d.dump(v,clean);
            WrFrames::check(clean.size()<=1048576);
            frame(song?'S':'H',clean);
            song=true;
            continue;
        }
        WrFrames::check(section && v.type==json::Type::Array && d.size(v)==3);
        for(unsigned j=0;j<3;++j) WrFrames::check(d.at(v,j).type==json::Type::Number);
        double t=d.at(v,0).num,l=d.at(v,1).num,len=d.at(v,2).num;
        WrFrames::check(std::isfinite(t)&&t>=0&&t>=last&&l>=0&&l<2*keys&&l==std::floor(l)&&
                        len>=0&&len<=std::numeric_limits<float>::max()&&double(float(len))==len);
        last=t;
        uint64_t bits;
        std::memcpy(&bits,&t,8);
        wrLittle(rows,bits,8);
        wrLittle(rows,uint64_t(l),2);
        std::memcpy(&bits,&len,8);
        wrLittle(rows,bits,8);
        if(rows.size()==8192*18) flush();
    }
    WrFrames::check(source.eof()&&!source.bad()&&last>=0);
    flush();
    out.put('E');
    out.write("\0\0\0\0\0\0\0\0",8);
    auto digest=hash.finish();
    out.write(reinterpret_cast<const char*>(digest.data()),32);
}

inline int wrCommand(const char* in,const char* dest){
    namespace fs=std::filesystem;
    try {
        auto path=fs::u8path(dest);
        if(!endsWithI(dest,".ghx5wr")||fs::exists(path)) throw std::runtime_error("expected a new .ghx5wr file");
        std::ifstream input(fs::u8path(in),std::ios::binary);
        if(!input) throw std::runtime_error("cannot open JSONL");
        std::ofstream output(path,std::ios::binary);
        if(!output) throw std::runtime_error("cannot create GHX5WR");
        try {
            output.exceptions(std::ios::badbit|std::ios::failbit);
            createWr(input,output);
            output.close();
        } catch(...){
            output.exceptions(std::ios::goodbit);
            output.close();
            std::error_code ec;
            fs::remove(path,ec);
            throw;
        }
        return 0;
    } catch(const std::exception& e){std::fprintf(stderr,"GHX5WR: %s\n",e.what());return 1;}
}
}
