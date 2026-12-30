#pragma once
#include "json.hpp"
#include "keys.hpp"
#include <cmath>
#include <set>
#include <stdexcept>
namespace ghx_trial {
inline void validate_fields(const json::Document& doc,const json::Value& obj,bool section,uint64_t& keys) {
    using T=json::Type;
    auto check=[](bool ok){if(!ok) throw std::invalid_argument("invalid WR metadata");};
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
}
}
