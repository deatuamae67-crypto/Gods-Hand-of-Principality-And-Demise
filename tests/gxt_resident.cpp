#include "chart.hpp"
#include "vfs.hpp"
#ifdef GH_ENABLE_GHX
#include "ghx_paged.hpp"
#endif
#include "ghx_chart.hpp"
#include "gxt_writer.hpp"
#include <fstream>
#include <iostream>
int main(int argc,char** argv) {
#ifdef GH_ENABLE_GHX
    if(argc==5 && std::string(argv[1])=="--zip-explicit") {
        gh::vfs::setMounts({{"mounted",{{argv[2],""}}}});
        std::string path=std::string("mounted/")+argv[3];
        gh::GhxGameplaySource source(path,"Every Note Explicit",true,{},8192);
        return source.metadata().explicitWr && source.chronological() &&
               std::to_string(source.count())==argv[4] ? 0 : 17;
    }
    if(argc==5 && std::string(argv[1])=="--zip") {
        gh::vfs::setMounts({{"mounted",{{argv[2],""}}}});
        std::string path=std::string("mounted/")+argv[3];
        gh::Chart chart;
        std::string error;
        if(!gh::isGhxChart(path) || !gh::loadGhxChart(path,"Zip",chart,error,true)){
            std::cerr<<error<<'\n';
            return 15;
        }
        const auto total=chart.playerNotes+chart.opponentNotes;
        std::cout<<"ZIP gameplay total "<<total.str()<<'\n';
        return total.str()==argv[4]?0:16;
    }
    if(argc==3 && std::string(argv[1])=="--mirror-wr") {
        gh::GhxGameplaySource source(argv[2],"Normal",true,{},2);
        for(int pass=0;pass<3;++pass) {
            unsigned side=pass==1 ? 0 : 1;
            const auto& chart=source.metadata();
            if(chart.playerNotes.str()!=(side?"3":"0") ||
               chart.opponentNotes.str()!=(side?"0":"3") ||
               source.normalPlayerNotes().str()!=chart.playerNotes.str() ||
               source.normalOpponentNotes().str()!=chart.opponentNotes.str()) return 12;
            size_t seen=0;
            while(!source.done()) for(const auto& row:source.next()) {
                if(row.note.side!=side || row.id!=seen++) return 13;
            }
            if(seen!=3) return 14;
            if(pass<2) source.mirrorWr();
        }
        return 0;
    }
#endif
    if(argc==3) {
        if(!gh::isGhxChart(argv[1]) || !gh::peekGhxChart(argv[1]).isChart ||
           std::to_string(gh::ghxDeclaredNotes(argv[1]))!=argv[2]) return 7;
        gh::Chart chart;
        std::string error;
        if(!gh::loadGhxChart(argv[1],"normal",chart,error,true)) {
            std::cerr<<error<<'\n';
            return 5;
        }
        if (std::string(argv[1]).find(".wr.gxt.ghx") != std::string::npos || std::string(argv[1]).ends_with(".ghx5wr")) {
            if (!chart.explicitWr || !chart.preserveIndividualNotes) return 9;
            const auto before=chart.notes.size();
            chart.multiplyNotes(3);
            if (chart.addJacks(2,1000)!=0 || chart.notes.size()!=before) return 10;
            for (const auto& note:chart.notes) if(note.count32()!=1) return 11;
        }
        auto total=chart.playerNotes+chart.opponentNotes;
        std::cout<<argv[1]<<" gameplay total "<<total.str()<<'\n';
        return total.str()==argv[2] ? 0 : 6;
    }
    using namespace ghx_trial;
    auto bits=[](double t){return std::bit_cast<uint64_t>(t);};
    Row hold{bits(100.25),1,bits(250.5),0,0};
    std::vector<Row> rows{hold,hold,{bits(500),2,0,0,0}};
    auto data=write_chart(rows,{{"song.json",R"({"song":"probe","bpm":120,"speed":1})"},
        {"sections.json",R"([{"lengthInSteps":16,"mustHitSection":true}])"},{"types.json","[]"}});
    const std::string path="probe.gxt.ghx";
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),data.size());
    out.close();
    if(!out) return 1;
    if(!gh::isGhxChart(path) || gh::peekGhxChart(path).song!="probe" ||
       gh::ghxDeclaredNotes(path)!=rows.size()) return 8;
    gh::Chart chart;
    std::string error;
    if(!gh::loadGhxChart(path,"normal",chart,error,true)){
        std::cerr<<error<<'\n';
        return 2;
    }
    if(chart.notes.size()!=3 || !chart.preserveIndividualNotes) return 3;
    unsigned holds=0;
    for(const auto& n:chart.notes)
        if(n.time==100.25 && n.length==250.5f && n.count32()==1) ++holds;
    return holds==2?0:4;
}
