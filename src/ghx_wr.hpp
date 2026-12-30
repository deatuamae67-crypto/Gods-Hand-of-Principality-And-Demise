#pragma once
#include "gxt_engine.hpp"
#include "ghx_wr_fields.hpp"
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
    validate_fields(song,song.root(),false,keys);
    for(size_t i=0;i<sections.size(sections.root());++i)
        validate_fields(sections,sections.at(sections.root(),i),true,keys);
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
