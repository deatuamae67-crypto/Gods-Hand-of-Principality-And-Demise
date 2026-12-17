#pragma once
#include "chart_stream.hpp"
#include <algorithm>
#include <atomic>

namespace gh {
constexpr const char* kGhxExt=".ghx";
constexpr uint64_t kGhxMaxNotes=1000000000ull; // legacy GHC threshold
constexpr const char* kGhxStopped="stopped: nothing was saved";
void setGhxListedPast(uint64_t);
uint64_t ghxListedPast();
enum class GhxExportPhase { preparing, hashing, writing, verifying, publishing, complete };
struct GhxProgress {
    std::atomic<uint64_t> written{0},total{0};
    std::atomic<bool> cancel{false};
    std::atomic<GhxExportPhase> phase{GhxExportPhase::preparing};
    uintmax_t minFreeBytes=1u<<20; // Configure before starting the worker.
    double fraction() const {const auto t=total.load();return t?std::min(1.0,double(written.load())/double(t)):0.0;}
};
std::string ghxProgressText(const GhxProgress&);
void setGhxProgress(GhxProgress*);
bool hasGhxExtension(const std::string&);
bool isGhxChart(const std::string&);
// The loose-audio loader uses resident playback even in full builds.
bool isResidentGhxAutoChart(const std::string&);
ChartPeek peekGhxChart(const std::string&);
bool loadGhxChart(const std::string&,const std::string&,Chart&,std::string&,bool extraKeys=true);
// Resident stream adapter; preserves every admitted physical occurrence.
bool readGhxChart(const std::string&,std::string&,StreamedNotes&,std::string&,bool* autoChart=nullptr);
bool readGhxChartJson(const std::string&,std::string&);
struct GhxWriteStats {
    uint64_t notes=0,blocks=0,bytes=0,leftOut=0,eventsMoved=0;
    bool countedOnce=false,listed=false,tooBig=false;
    uint64_t estimate=0;
    bool asGhc=false;
    std::string whyGhc;
    Count total;
};
Count streamedTotal(const StreamedNotes&);
// Exact direct JSON import; unlike the ordinary engine's numeric chart
// representation, this preserves source tokens. No implicit legacy migration.
bool writeExplicitJsonGhx(const std::string&,const std::string&,std::string&,GhxWriteStats* = nullptr);
// Strict native exports require physical unit records and a fresh destination.
// Count expansion/reduction and automatic GHC fallback are intentionally refused.
bool writeGhx(const std::string&,const std::string&,const StreamedNotes&,std::string&,GhxWriteStats* = nullptr,bool countEachOnce=false);
bool writeChartAsGhx(const std::string&,const Chart&,std::string&,GhxWriteStats* = nullptr,bool countEachOnce=false);
bool writeOwnChart(const std::string&,const std::string&,const StreamedNotes&,std::string&,std::string&,GhxWriteStats* = nullptr);
bool writeChartAsOwn(const std::string&,const Chart&,std::string&,std::string&,GhxWriteStats* = nullptr);
// Explicit legacy GHC export is separate from strict GHX.
bool writeOwnGhc(const std::string&,const std::string&,const StreamedNotes&,std::string&,GhxWriteStats* = nullptr);
bool writeChartAsOwnGhc(const std::string&,const Chart&,std::string&,GhxWriteStats* = nullptr);
struct OwnChartPlan {
    Count total;
    bool pastBillion=false,asGhc=false;
    uint64_t estimate=0;
    size_t blockTarget=0;
    std::string whyGhc;
};
OwnChartPlan planOwnChart(const std::string&,const StreamedNotes&);
std::string ghcBeside(const std::string&);
std::string ghxBytesText(uint64_t);
bool isLegacyOwnChart(const std::string&);
// The compatibility entry point refuses automatic legacy migration.
bool convertLegacyToGhx(const std::string&,std::string&,std::string&,GhxWriteStats* = nullptr,bool countEachOnce=false);
}
