#pragma once
#include "ghx_pages.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>
#if defined(_LIBCPP_VERSION)
#include <locale>
#include <sstream>
#include <string>
#endif

namespace gh {
// A record's number as a double, for display only. Apple's and the Android
// NDK's libc++ have no floating-point from_chars: there a classic-locale
// stream reads it (no decimal comma), the same number for any chart token.
inline bool ghxTimelineDouble(std::string_view text,double& value){
#if defined(_LIBCPP_VERSION)
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    in>>std::noskipws>>value;
    return bool(in)&&in.eof();
#else
    auto r=std::from_chars(text.data(),text.data()+text.size(),value);
    return r.ec==std::errc{}&&r.ptr==text.data()+text.size();
#endif
}
// Display-only projection of an exact record. Never use these doubles to
// rewrite a note: visual coordinates are deliberately approximate.
// Mouse coordinates are only a UI input. Convert displacement to a signed
// integer delta, not a rounded absolute timestamp.
inline int64_t ghxTimelineDelta(double pixels,double width,int64_t windowMs) {
    if(!std::isfinite(pixels)||!std::isfinite(width)||width<=0||windowMs<=0)return 0;
    auto fraction=std::clamp(pixels/width,-1.0,1.0);
    return static_cast<int64_t>(std::llround(fraction*double(std::min<int64_t>(windowMs,1000000000))));
}
inline int64_t ghxTimelineLaneDelta(double pixels,double rowHeight) {
    if(!std::isfinite(pixels)||!std::isfinite(rowHeight)||rowHeight<=0)return 0;
    return static_cast<int64_t>(std::llround(std::clamp(pixels/rowHeight,-12.0,12.0)));
}
inline int64_t ghxTimelineZoom(int64_t windowMs,bool zoomIn) {
    windowMs=std::clamp<int64_t>(windowMs,125,64000);
    return zoomIn?std::max<int64_t>(125,windowMs/2):std::min<int64_t>(64000,windowMs*2);
}
struct GhxTimelineRow {
    size_t index=0;
    int64_t lane=0;
    double left=0,right=0; // fractions of the current time window
    bool sustain=false,tailVisible=false;
};
// Fixed-track projection; keep a distinct entry for every physical row,
// including coincident heads. Geometry is display-only.
struct GhxPianoMark {
    size_t index;
    double x,tail,y;
    bool sustain,tailVisible;
};
inline std::vector<GhxPianoMark> ghxPianoMarks(const std::vector<GhxTimelineRow>& rows,
        int64_t firstLane,int tracks,double left,double width,double top,double height) {
    std::vector<GhxPianoMark> marks;
    if(tracks<=0||width<=0||height<=0)return marks;
    for(const auto& r:rows){
        if(r.lane<firstLane)continue;
        // Unsigned subtraction avoids overflow across signed extremes.
        auto offset=uint64_t(r.lane)-uint64_t(firstLane);
        if(offset>=uint64_t(tracks))continue;
        marks.push_back({r.index,left+r.left*width,left+r.right*width,
            top+(double(offset)+0.5)*height,r.sustain,r.tailVisible});
    }
    return marks;
}
inline std::vector<size_t> ghxPianoHits(const std::vector<GhxPianoMark>& marks,double x,double y,double radius=9) {
    std::vector<size_t> ids;
    for(const auto& m:marks)
        if(std::abs(m.y-y)<=radius&&std::abs(m.x-x)<=radius)ids.push_back(m.index);
    return ids;
}
inline std::vector<size_t> ghxPianoRectangle(const std::vector<GhxPianoMark>& marks,
        double x0,double y0,double x1,double y1) {
    if(x1<x0)std::swap(x0,x1);
    if(y1<y0)std::swap(y0,y1);
    std::vector<size_t> ids;
    for(const auto& m:marks)
        if(m.x>=x0&&m.x<=x1&&m.y>=y0&&m.y<=y1)ids.push_back(m.index);
    return ids;
}
inline std::vector<GhxTimelineRow> ghxTimelineRows(const GhxPage& page,double begin,double end) {
    std::vector<GhxTimelineRow> result;
    if(!std::isfinite(begin)||!std::isfinite(end)||!(end>begin))return result;
    for(size_t i=0;i<page.records.size();++i){
        std::string_view s=page.records[i].json;
        size_t pos=0;
        auto ws=[&]{while(pos<s.size()&&(s[pos]==' '||s[pos]=='\t'||s[pos]=='\r'||s[pos]=='\n'))++pos;};
        auto token=[&]{
            ws();auto start=pos;
            while(pos<s.size()&&s[pos]!=','&&s[pos]!=']'&&s[pos]!=' '&&s[pos]!='\t'&&s[pos]!='\r'&&s[pos]!='\n')++pos;
            auto v=s.substr(start,pos-start);ws();return v;
        };
        ws();if(pos==s.size()||s[pos++]!='[')continue;
        auto a=token();if(pos==s.size()||s[pos++]!=',')continue;
        auto b=token();if(pos==s.size()||s[pos++]!=',')continue;
        auto c=token();
        if(a.empty()||b.empty()||c.empty())continue;
        double start=0,length=0;int64_t lane=0;
        auto rb=std::from_chars(b.data(),b.data()+b.size(),lane);
        if(!ghxTimelineDouble(a,start)||!ghxTimelineDouble(c,length)||
           rb.ec!=std::errc{}||rb.ptr!=b.data()+b.size()||
           !std::isfinite(start)||!std::isfinite(length))continue;
        double finish=start+std::max(0.0,length);
        if(!std::isfinite(finish))continue;
        // Exact inclusion was decided by the effective query, not these
        // rounded values. Clamp display-only positions to the viewport.
        auto fraction=[&](double value){return std::clamp((value-begin)/(end-begin),0.0,1.0);};
        result.push_back({i,lane,fraction(start),fraction(finish),length>0,length>0&&finish>=begin&&finish<=end});
    }
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){
        return a.lane<b.lane||(a.lane==b.lane&&a.index<b.index);
    });
    return result;
}
}
