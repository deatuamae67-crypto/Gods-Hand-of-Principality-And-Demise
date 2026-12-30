#pragma once
#include "gxt_engine.hpp"
#include <set>
#include <cmath>
#include <cstring>

namespace ghx_trial {
// Strict multi-key profile. A suffix requests validation, never certification.
inline void validate_wr(Bundle& bundle) {
    auto check=[](bool ok) {
        if (!ok) throw std::invalid_argument("invalid explicit WR profile");
    };
    const auto& m=bundle.metadata();
    check(m.size()==3 && bundle.count()>0);
    json::Document song, sections, types;
    using T=json::Type;
    check(song.parse(m.at("song.json")) && sections.parse(m.at("sections.json")) &&
          types.parse(m.at("types.json")) && types.root().type==T::Array &&
          !types.size(types.root()) && sections.root().type==T::Array);
    uint64_t keys=4;
    auto fields=[&](const json::Document& doc,const json::Value& obj,bool section) {
        check(obj.type==T::Object);
        std::set<std::string_view> seen;
        for(size_t j=0;j<doc.size(obj);++j){
            auto key=doc.keyAt(obj,j);
            check(seen.insert(key).second);
            const auto& v=doc.valAt(obj,j);
            if(key=="bpm" || (!section && key=="speed") ||
               (section && (key=="lengthInSteps" || key=="sectionBeats")))
                check(v.type==T::Number && std::isfinite(v.num) && v.num>0);
            else if(!section && key=="keyCount") {
                check(v.type==T::Number && v.num>=1 && v.num<=gh::kMaxKeys && std::floor(v.num)==v.num);
                keys=uint64_t(v.num);
            }
            else if(!section && key=="song")
                check(v.type==T::String && !doc.str(v).empty());
            else if((section && (key=="mustHitSection" || key=="changeBPM" ||
                                key=="altAnim" || key=="gfSection")) ||
                    (!section && key=="needsVoices"))
                check(v.type==T::Bool);
            else check(false);
        }
        if(!section) check(doc.get(obj,"song") && doc.get(obj,"bpm"));
        else if(json::Document::boolean(doc.get(obj,"changeBPM"),false)) check(doc.get(obj,"bpm"));
    };
    fields(song,song.root(),false);
    for(size_t i=0;i<sections.size(sections.root());++i)
        fields(sections,sections.at(sections.root(),i),true);
    uint64_t previous=0;
    for(uint64_t i=0;i<bundle.count();++i){
        auto r=bundle.at(i);
        double t,d;
        std::memcpy(&t,&r[0],8);
        std::memcpy(&d,&r[2],8);
        check(std::isfinite(t) && t>=0 && r[1]<2*keys && std::isfinite(d) && d>=0 &&
              d<=std::numeric_limits<float>::max() && double(float(d))==d &&
              r[3]>=previous && !r[4]);
        previous=r[3];
    }
}
}
