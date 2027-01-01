#pragma once
#include "count.hpp"
#include <map>
#include "zstd.h"
#include <algorithm>
#include <type_traits>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace gh::layered {
inline constexpr size_t kMaxManifestBytes = size_t(64) << 20;
inline constexpr size_t kMaxFrameUncompressed = size_t(1) << 20;

template <class To, class From>
inline To bitCast(const From& src) noexcept {
    static_assert(sizeof(To) == sizeof(From) && std::is_trivially_copyable_v<To> && std::is_trivially_copyable_v<From>);
    To dst{};
    std::memcpy(&dst, &src, sizeof(To));
    return dst;
}
inline void check(bool valid) {
    if (!valid) throw std::runtime_error("Invalid GHXL0001 stream or budget exceeded");
}
inline std::string bytes(std::istream& f, size_t n, size_t maxBytes = kMaxManifestBytes) {
    check(n && n <= maxBytes);
    std::string x(n, 0);
    check(bool(f.read(x.data(), n)));
    return x;
}
inline uint64_t le(std::string_view x) {
    uint64_t v = 0;
    for (size_t i = x.size(); i;) v = (v << 8) | static_cast<unsigned char>(x[--i]);
    return v;
}
inline std::string header(std::istream& f) {
    check(bytes(f, 8, 8) == "GHXL0001");
    return bytes(f, le(bytes(f, 4, 4)), kMaxManifestBytes);
}
inline bool probe(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    char id[8];
    return f.read(id, 8) && std::memcmp(id, "GHXL0001", 8) == 0;
}
template <class Emit>
void blocks(std::istream& f, size_t sections, Emit emit) {
    struct DCtx {
        ZSTD_DCtx* p = ZSTD_createDCtx();
        ~DCtx() {
            if (p) ZSTD_freeDCtx(p);
        }
    } dctx;
    check(dctx.p != nullptr);
    const size_t maxFrameComp = ZSTD_compressBound(kMaxFrameUncompressed);
    size_t prev = 0, steps = 0, rows = 0;
    uint64_t budget = uint64_t(1) << 30;
    std::map<std::pair<size_t,std::string>,std::pair<unsigned,Count>> taps;
    size_t cached = 0;
    std::string y;
    while (f.peek() != EOF) {
        size_t s = le(bytes(f, 2, 2)), width = le(bytes(f, 1, 1)), depth = le(bytes(f, 2, 2));
        auto n = le(bytes(f, 4, 4));
        double t = bitCast<double>(le(bytes(f, 8, 8)));
        steps += depth;
        check(s >= prev && s < sections && depth && depth <= 512 && steps <= 600000 && std::isfinite(t) && t >= 0 && t < 1e12 &&
              (width == 1 || (width == 16 && depth == 1)));
        prev = s;
        const size_t origDepth = depth;
        auto x = bytes(f, n, maxFrameComp);
        std::pair<size_t,std::string> key;
        if (depth > 1) {
            key = {depth,x};
            auto it = taps.find(key);
            if (it != taps.end()) {
                check(++rows <= 1000000);
                emit(s,t,it->second.first,0,0,false,it->second.second);
                continue;
            }
        }
        Count copies(1);
        while (depth--) {
            auto len = ZSTD_getFrameContentSize(x.data(), x.size());
            auto fcs = ZSTD_findFrameCompressedSize(x.data(), x.size());
            check(len && len <= kMaxFrameUncompressed && len <= budget && !ZSTD_isError(fcs) && fcs == x.size());
            budget -= len;
            y.resize(size_t(len));
            check(ZSTD_decompressDCtx(dctx.p, y.data(), y.size(), x.data(), x.size()) == len);
            if (depth) {
                size_t k = ZSTD_findFrameCompressedSize(y.data(), y.size());
                check(!ZSTD_isError(k) && k && k <= y.size() && y.size() % k == 0 && y.size() / k <= 32);
                check(std::memcmp(y.data(), y.data() + k, y.size() - k) == 0);
                copies = copies.times(y.size() / k);
                y.resize(k);
            }
            x.swap(y);
        }
        auto send = [&](unsigned lane, double h, unsigned type, bool alt, const Count& c) {
            check(++rows <= 1000000 && (width == 16 || lane < 8) && std::isfinite(t) && t >= 0 && t < 1e12 && std::isfinite(h) &&
                  h >= 0 && h < 1e12);
            emit(s, t, lane, h, type, alt, c);
        };
        if (width == 16) {
            check(x.size() % 16 == 0);
            for (std::string_view v = x; !v.empty(); v.remove_prefix(16)) {
                t = bitCast<double>(le(v.substr(0, 8)));
                check((unsigned char)v[14] <= 1 && !v[15]);
                send((unsigned char)v[8], bitCast<float>(uint32_t(le(v.substr(9, 4)))), (unsigned char)v[13], v[14] != 0,
                     Count(1));
            }
        } else if ((unsigned char)x.front() < 8 && std::all_of(x.begin(), x.end(), [&](char c) { return c == x.front(); })) {
            auto count = copies.times(x.size());
            if (origDepth > 1 && cached + key.second.size() <= (8u<<20) && taps.size()<4096) {
                cached += key.second.size();
                taps.emplace(std::move(key), std::make_pair(unsigned(x.front()), count));
            }
            send(static_cast<unsigned char>(x.front()), 0, 0, false, count);
        } else {
            check(origDepth == 1 && copies == Count(1));
            for (unsigned char c : x) {
                t += (c >> 3) / 1024.0;
                send(c & 7, 0, 0, false, Count(1));
            }
        }
    }
    check(f.eof() && !f.bad());
}
}
