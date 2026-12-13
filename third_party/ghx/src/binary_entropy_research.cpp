#include "ghx/binary_entropy_research.hpp"
#include "ghx/codec.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace ghx::research {
namespace {
using U=std::uint64_t;
using S=std::string;
using V=std::string_view;
using F=std::array<U,2>;
using IDs=std::vector<unsigned char>;
constexpr U L=U(1)<<23;
void need(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
void put(S& s,U n,unsigned width){for(unsigned i=0;i<width;++i)s.push_back(char((n>>(8*i))&255));}
struct Cursor {
    V data;std::size_t pos=0;
    V take(std::size_t n){need(n<=data.size()-pos,"short entropy extent");auto v=data.substr(pos,n);pos+=n;return v;}
    U le(unsigned n){U v=0;auto bytes=take(n);for(unsigned i=0;i<n;++i)v|=U(static_cast<unsigned char>(bytes[i]))<<(8*i);return v;}
    bool done()const{return pos==data.size();}
};
F train(const IDs& ids,unsigned p,unsigned ctx){
    std::array<F,2> counts{};unsigned prev=0;
    for(auto b:ids){++counts[ctx?prev:0][b];prev=b;}
    U scale=U(1)<<p;
    auto q=[&](const F& c){auto n=c[0]+c[1];return n?std::max<U>(1,std::min<U>(scale-1,(c[0]*scale+n/2)/n)):scale/2;};
    auto a=q(counts[0]);return {a,ctx?q(counts[1]):a};
}
S decode_outer(unsigned codec,V bytes,std::size_t n){
    need(codec==0||codec==1||codec==2||codec==21,"invalid entropy byte codec");
    need(n>0&&n<=max_block&&!bytes.empty(),"invalid entropy byte extent");
    if(codec==21){S framed(1,'\0');framed.append(bytes);return decode_block(21,framed,n);}
    return decode_block(codec,bytes,n);
}
}

S decode_binary_entropy(V wire,std::size_t expected){
    need(expected>0&&expected<=max_block&&wire.size()>5&&wire.size()<=max_block,"entropy frame extent");
    Cursor outer{wire};auto codec=unsigned(outer.le(1));auto n=std::size_t(outer.le(4));
    S body=decode_outer(codec,outer.take(wire.size()-outer.pos),n);
    Cursor c{body};auto p=unsigned(c.le(1)),ctx=unsigned(c.le(1));
    auto rows=c.le(4);F f{c.le(2),c.le(2)};
    need((p==12||p==16)&&ctx<=1&&rows>=2&&rows<=expected/9,"invalid entropy model");
    U scale=U(1)<<p;
    need(f[0]>0&&f[0]<scale&&f[1]>0&&f[1]<scale&&(ctx||f[0]==f[1]),"invalid entropy frequencies");
    std::array<V,2> keys;
    for(auto& key:keys){auto len=c.le(4);need(len>4&&len<=max_note+4,"invalid entropy key");key=c.take(std::size_t(len));}
    need(keys[0]!=keys[1],"duplicate entropy keys");
    U x=c.le(4);need(x>=L&&x<L*256,"invalid entropy state");
    unsigned prev=0;S out;out.reserve(expected);IDs ids;ids.reserve(std::size_t(rows));bool used_one=false;
    for(U i=0;i<rows;++i){
        auto zero=f[ctx?prev:0],slot=x&(scale-1);unsigned b=slot>=zero?1:0;
        need(i!=0||b==0,"invalid first entropy key");
        auto freq=b?scale-zero:zero,start=b?zero:0;
        x=freq*(x>>p)+slot-start;
        while(x<L)x=(x<<8)|c.le(1);
        ids.push_back(static_cast<unsigned char>(b));prev=b;used_one|=b!=0;
        auto key=keys[b];auto note=key.substr(4);
        need(out.size()<=expected&&8+note.size()<=expected-out.size(),"entropy output budget");
        out.append(key.substr(0,4));put(out,note.size(),4);out.append(note);
    }
    need(c.done()&&x==L&&out.size()==expected&&used_one&&train(ids,p,ctx)==f,"entropy termination or model mismatch");
    return out;
}

}
