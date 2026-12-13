#include "ghx/temporal.hpp"
#include "ghx/codec.hpp"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>
#include <limits>

namespace ghx {
namespace {
using U=std::uint64_t;
using V=std::string_view;
void check(bool b,const char* msg) { if(!b) throw std::runtime_error(msg); }
bool digit(char c) { return c>='0' && c<='9'; }
bool space(char c) { return c==' ' || c=='\t' || c=='\r' || c=='\n'; }
// Normalized finite decimal: sign, significant digits, decimal point position.
// Compare exactly, without expanding an exponent or converting to float.
struct Time {
    int sign=0;
    std::int64_t point=0;
    std::string digits;
    static Time parse(V s) {
        check(!s.empty() && s.size()<=max_note,"invalid timestamp length");
        Time t; std::size_t p=0; bool neg=s[p]=='-';
        if(neg) ++p;
        check(p<s.size() && digit(s[p]),"invalid timestamp");
        auto start=p;
        while(p<s.size() && digit(s[p])) ++p;
        check(p-start==1 || s[start]!='0',"invalid leading zero");
        t.point=static_cast<std::int64_t>(p-start);
        t.digits.assign(s.substr(start,p-start));
        if(p<s.size() && s[p]=='.') {
            start=++p; while(p<s.size() && digit(s[p])) ++p;
            check(p>start,"empty decimal fraction");
            t.digits.append(s.substr(start,p-start));
        }
        if(p<s.size() && (s[p]=='e'||s[p]=='E')) {
            ++p; bool negative=false;
            if(p<s.size() && (s[p]=='-'||s[p]=='+')) negative=s[p++]=='-';
            check(p<s.size() && digit(s[p]),"invalid decimal exponent");
            std::int64_t exponent=0;
            while(p<s.size() && digit(s[p])) {
                exponent=exponent*10+(s[p++]-'0');
                check(exponent<=1000000000,"timestamp exponent exceeds index limit");
            }
            t.point+=negative?-exponent:exponent;
        }
        check(p==s.size(),"invalid timestamp suffix");
        auto first=t.digits.find_first_not_of('0');
        if(first==std::string::npos) return {};
        t.point-=static_cast<std::int64_t>(first);
        t.digits.erase(0,first);
        while(t.digits.back()=='0') t.digits.pop_back();
        t.sign=neg?-1:1;
        return t;
    }
    friend bool operator<(const Time& a,const Time& b) {
        if(a.sign!=b.sign) return a.sign<b.sign;
        if(!a.sign) return false;
        int cmp=0;
        if(a.point!=b.point) cmp=a.point<b.point?-1:1;
        else {
            // With trailing zeroes removed, lexicographic order is numeric
            // order for equal decimal-point positions.
            cmp=a.digits.compare(b.digits);
        }
        return a.sign>0?cmp<0:cmp>0;
    }
};
// Exact bounded decimal addition. Exponents are not expanded until the
// significant-digit span has been checked; no floating point is involved.
Time endpoint(const Time& a,const Time& b) {
    if(b.sign<=0) return a;
    if(!a.sign) return b;
    auto low=std::min(a.point-static_cast<std::int64_t>(a.digits.size()),
                      b.point-static_cast<std::int64_t>(b.digits.size()));
    auto width=std::max(a.point,b.point)-low;
    check(width>0 && width<=4096,"sustain endpoint exceeds exact arithmetic span");
    auto align=[&](const Time& x) {
        auto result=std::string(static_cast<std::size_t>(std::max(a.point,b.point)-x.point),'0')+x.digits;
        result.resize(static_cast<std::size_t>(width),'0');
        return result;
    };
    auto x=align(a),y=align(b);
    std::string result(static_cast<std::size_t>(width),'0');
    int sign=1;
    if(a.sign>0) {
        int carry=0;
        for(std::size_t i=x.size();i--;) {
            int v=(x[i]-'0')+(y[i]-'0')+carry;
            result[i]=char('0'+v%10); carry=v/10;
        }
        if(carry) result.insert(result.begin(),char('0'+carry));
    } else {
        if(x>y) { std::swap(x,y); sign=-1; }
        int borrow=0;
        for(std::size_t i=x.size();i--;) {
            int v=(y[i]-'0')-(x[i]-'0')-borrow;
            borrow=v<0; if(borrow) v+=10;
            result[i]=char('0'+v);
        }
    }
    auto first=result.find_first_not_of('0');
    if(first==std::string::npos) return {};
    Time t; t.sign=sign;
    t.point=low+static_cast<std::int64_t>(result.size()-first);
    t.digits=result.substr(first);
    while(t.digits.back()=='0') t.digits.pop_back();
    return t;
}
struct Interval { Time start,end; };
Interval interval(V json) {
    std::size_t p=0;
    while(p<json.size() && space(json[p])) ++p;
    check(p<json.size() && json[p++]=='[',"invalid note array");
    auto token=[&]() {
        while(p<json.size() && space(json[p])) ++p;
        auto first=p;
        while(p<json.size() && json[p]!=',' && json[p]!=']' && !space(json[p])) ++p;
        auto value=json.substr(first,p-first);
        while(p<json.size() && space(json[p])) ++p;
        return value;
    };
    auto t=Time::parse(token());
    check(p<json.size() && json[p++]==',',"invalid note separator");
    token(); // lane already structurally validated
    check(p<json.size() && json[p++]==',',"invalid note separator");
    auto sustain=Time::parse(token());
    return {t,endpoint(t,sustain)};
}
bool equal(const Time& a,const Time& b) { return !(a<b) && !(b<a); }
U get32(V s,std::size_t p) {
    check(p<=s.size() && 4<=s.size()-p,"invalid cached record");
    U n=0; for(unsigned i=0;i<4;++i) n|=U(static_cast<unsigned char>(s[p+i]))<<(8*i);
    return n;
}
}
std::array<std::string,3> temporal_bounds(V raw) {
    Time lo,hi,end; bool empty=true;std::size_t p=0;
    while(p<raw.size()) {
        auto n=get32(raw,p+4);p+=8;
        check(n>0 && n<=max_note && n<=raw.size()-p,"invalid record for temporal bounds");
        auto t=interval(raw.substr(p,static_cast<std::size_t>(n)));p+=static_cast<std::size_t>(n);
        if(empty || t.start<lo) lo=t.start;
        if(empty || hi<t.start) hi=t.start;
        if(empty || end<t.end) end=t.end;
        empty=false;
    }
    check(!empty,"empty block");
    auto spelling=[](const Time& t) {
        if(!t.sign) return std::string("0");
        auto exponent=t.point-static_cast<std::int64_t>(t.digits.size());
        check(exponent>=-1000000000 && exponent<=1000000000,"index exponent exceeds limit");
        return (t.sign<0?std::string("-"):std::string())+t.digits+"e"+std::to_string(exponent);
    };
    return {spelling(lo),spelling(hi),spelling(end)};
}
void validate_temporal_bounds(const std::array<std::string,3>& b) {
    auto lo=Time::parse(b[0]),hi=Time::parse(b[1]),end=Time::parse(b[2]);
    check(!(hi<lo) && !(end<hi),"invalid embedded temporal bounds");
}
void compare_temporal_bounds(const std::array<std::string,3>& a,const std::array<std::string,3>& b) {
    for(unsigned i=0;i<3;++i)check(equal(Time::parse(a[i]),Time::parse(b[i])),"embedded temporal bounds mismatch");
}
}  // namespace ghx
