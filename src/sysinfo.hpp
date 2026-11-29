// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// What the detailed FPS counter shows besides the frame rate: the game's
// memory and processor use, the system's memory, and the hardware (processor,
// graphics card, OpenGL version, system). Windows, Linux, macOS and Android.
// Kept apart from raylib.h: the Windows and OpenGL headers clash with it.
#pragma once

#include <cstdint>
#include <string>

namespace gh::sysinfo {

struct Hardware {
    std::string cpu;        // "AMD Ryzen 7 5800X 8-Core Processor"
    std::string gpu;        // OpenGL's renderer: "NVIDIA GeForce RTX 3060/PCIe/SSE2"
    std::string gl;         // OpenGL's version: "3.3.0 NVIDIA 535.54"
    std::string os;         // "Windows 10.0 (build 19045)", "Linux 6.5.0", "macOS (Darwin 24.1.0)"
    int threads = 0;        // logical processors
    uint64_t totalRam = 0;  // bytes (0: unknown)
};

// Queried once; the graphics card's names need the window's OpenGL context,
// so the first call has to come from the thread that draws.
const Hardware& hardware();

uint64_t processMemory();      // bytes the game holds in RAM now (resident / working set; 0: unknown)
uint64_t peakProcessMemory();  // the most it has held (0: unknown)
uint64_t systemMemoryUsed();   // bytes in use on the whole system (0: unknown)
double processCpuSeconds();    // processor time the game has used, all its threads together
// The game's processor use since the last call, 0 to 100 of the whole
// machine (-1 the first time: nothing to compare with yet).
double processCpuPercent();
// The processor's temperature in °C, and the sensor it came from (Linux and
// Android: hwmon's coretemp, k10temp... or a thermal zone); -1 and "" where
// the system does not say (Windows, macOS: behind privileged services).
double cpuTemperature(std::string* source = nullptr);

// The graphics card's use: how busy it is (0 to 100, -1 when the system does
// not say: Windows' GPU counters, AMD's and NVIDIA's on Linux, macOS, some
// Android phones) and its video memory in use and in all (bytes, 0 unknown).
// The memory comes from the card's own OpenGL extensions where there are
// some, so this is called from the thread that draws.
struct GpuUse {
    double busy = -1;
    uint64_t memUsed = 0, memTotal = 0, memFree = 0;  // memFree: AMD's OpenGL only says that
    bool ready = false;  // false until the system has been asked (the first half second)
};
GpuUse gpuUse();

// The device's language as the system names it ("pt-PT", "es_ES.UTF-8",
// "pt"...; "" when it does not say): Windows' user interface language,
// macOS's first preferred language, Android's configuration, LANG and the
// like elsewhere.
std::string deviceLanguage();

// "512.3 MB", "1.25 GB"
std::string formatBytes(uint64_t bytes);

}  // namespace gh::sysinfo
