// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
// Standalone multithreaded encoder for arbitrary-precision GHX7BIG1 nested Zstandard charts.

#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "count.hpp"
#include "json.hpp"

using namespace std;
using gh::Count;

static string fmtDbl(double v) {
    if (!isfinite(v) || v > 1e307) throw runtime_error("double out of finite JSON/BPM range");
    ostringstream os;
    os << setprecision(17) << v;
    return os.str();
}

static bool isSpamSection(size_t s) {
    return (s >= 128 && s <= 223) || (s >= 384 && s <= 447);
}

int main(int argc, char** argv) {
    if (argc < 6) {
        cerr << "Usage: encode_big <out.ghx> <shiftScale> <leafBits> <fanBits> <depth> [lvl=6] [litMode=2] [leafLvl=1] [--json <meta.json>] [--index <runs.index>]\n";
        return 1;
    }
    string outPath = argv[1];
    size_t shiftScale = stoul(argv[2]);
    int leafBits = atoi(argv[3]);
    int fanBits = atoi(argv[4]);
    int depth = atoi(argv[5]);
    int lvl = 6, litMode = 2, leafLvl = 1;
    string jsonPath = "zenith_verified.json";
    string idxPath = "zenith_verified.index";

    vector<int> optPos;
    for (int i = 6; i < argc; ++i) {
        string a = argv[i];
        if (a == "--json" && i + 1 < argc) jsonPath = argv[++i];
        else if (a == "--index" && i + 1 < argc) idxPath = argv[++i];
        else optPos.push_back(atoi(a.c_str()));
    }
    if (optPos.size() >= 1) lvl = optPos[0];
    if (optPos.size() >= 2) litMode = optPos[1];
    if (optPos.size() >= 3) leafLvl = optPos[2];
    else leafLvl = lvl;

    if (leafBits < 10 || leafBits > 16 || fanBits < 4 || fanBits > 12 || depth < 0 || depth > 200) {
        cerr << "Invalid tree parameters (need leafBits in [10,16], fanBits in [4,12], depth in [0,200])\n";
        return 1;
    }

    ifstream jf(jsonPath);
    if (!jf) throw runtime_error("cannot open metadata JSON: " + jsonPath);
    string jstr((istreambuf_iterator<char>(jf)), istreambuf_iterator<char>());
    json::Document doc;
    string jerr;
    if (!doc.parse(jstr, &jerr)) throw runtime_error("JSON parse error: " + jerr);

    const auto& root = doc.root();
    const auto* songV = doc.get(root, "song");
    const auto* typesV = doc.get(root, "types");
    const auto* stageV = doc.get(root, "stage");
    const auto* eventsV = doc.get(root, "events");
    const auto* secsV = doc.get(root, "sections");
    const auto* origStartsV = doc.get(root, "starts");
    if (!songV || !typesV || !stageV || !eventsV || !secsV || !origStartsV)
        throw runtime_error("missing fields in template JSON");

    size_t numSecs = doc.size(*secsV);
    size_t origN = doc.size(*origStartsV);
    if (origN != numSecs && origN != numSecs + 1) throw runtime_error("starts length mismatch");
    vector<uint64_t> origStarts(numSecs + 1);
    for (size_t i = 0; i < origN; ++i) {
        const auto& v = doc.at(*origStartsV, i);
        if (v.type == json::Type::Number) origStarts[i] = uint64_t(v.num);
        else {
            Count tmp;
            if (!Count::parse(doc.str(v), tmp) || !tmp.fits64()) throw runtime_error("bad orig start");
            origStarts[i] = tmp.w[0];
        }
    }
    if (origN == numSecs) origStarts[numSecs] = UINT64_MAX;

    ifstream idx(idxPath, ios::binary | ios::ate);
    if (!idx) throw runtime_error("cannot open run index: " + idxPath);
    size_t fsz = size_t(idx.tellg());
    idx.seekg(0);
    vector<char> raw(fsz);
    idx.read(raw.data(), fsz);
    size_t R = fsz / 24;

    uint64_t zenTotal = UINT64_MAX;
    vector<Count> start(R + 1);
    vector<array<char, 16>> rows(R);
    vector<Count> secStarts(numSecs + 1);
    Count cur(0);
    size_t curSec = 0;
    secStarts[0] = Count(0);
    for (size_t i = 0; i < R; ++i) {
        uint64_t o1 = 0, o2 = 0;
        memcpy(&o1, raw.data() + i * 24, 8);
        if (i + 1 < R) memcpy(&o2, raw.data() + (i + 1) * 24, 8);
        else o2 = zenTotal;
        while (curSec < numSecs && o1 >= origStarts[curSec + 1]) {
            ++curSec;
            secStarts[curSec] = cur;
        }
        if (o2 > origStarts[curSec + 1]) throw runtime_error("run crosses original section boundary");
        uint64_t runLen = o2 - o1;
        Count c(runLen);
        if (runLen > 100) {
            if (!isSpamSection(curSec)) throw runtime_error("spam run found outside spam sections");
            c.shiftLeft(shiftScale);
        }
        start[i] = cur;
        cur += c;
        memcpy(rows[i].data(), raw.data() + i * 24 + 8, 16);
    }
    while (curSec < numSecs) {
        ++curSec;
        secStarts[curSec] = cur;
    }
    start[R] = cur;

    double scaleD = ldexp(1.0, int(shiftScale));
    if (!isfinite(scaleD)) throw runtime_error("scale overflows double");

    string meta = "{\"song\":";
    doc.dump(*songV, meta);
    meta += ",\"types\":";
    doc.dump(*typesV, meta);
    meta += ",\"stage\":";
    doc.dump(*stageV, meta);
    meta += ",\"events\":";
    doc.dump(*eventsV, meta);
    meta += ",\"sections\":[";
    for (size_t s = 0; s < numSecs; ++s) {
        if (s) meta += ',';
        const auto& sec = doc.at(*secsV, s);
        if (!isSpamSection(s)) {
            doc.dump(sec, meta);
            continue;
        }
        meta += '{';
        for (size_t k = 0; k < doc.size(sec); ++k) {
            if (k) meta += ',';
            string_view key = doc.keyAt(sec, k);
            const auto& val = doc.valAt(sec, k);
            json::Document::dumpString(key, meta);
            meta += ':';
            if ((key == "bpm" || key == "lengthInSteps" || key == "sectionBeats") && val.type == json::Type::Number) {
                meta += fmtDbl(val.num * scaleD);
            } else {
                doc.dump(val, meta);
            }
        }
        meta += '}';
    }
    meta += "],\"starts\":[";
    for (size_t s = 0; s <= numSecs; ++s) {
        if (s) meta += ',';
        meta += '"' + secStarts[s].str() + '"';
    }
    meta += "]}";
    if (meta.size() > (8u << 20)) throw runtime_error("metadata > 8 MiB");

    string metaZ;
    {
        ZSTD_CCtx* cctx = ZSTD_createCCtx();
        vector<char> zb(ZSTD_compressBound(meta.size()) + 64);
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, 19);
        size_t n = ZSTD_compress2(cctx, zb.data(), zb.size(), meta.data(), meta.size());
        ZSTD_freeCCtx(cctx);
        if (ZSTD_isError(n)) throw runtime_error(ZSTD_getErrorName(n));
        metaZ.assign(zb.data(), n);
    }

    vector<Count> cap(depth + 1);
    cap[0] = Count(1);
    cap[0].shiftLeft(leafBits);
    for (int d = 1; d <= depth; ++d) {
        cap[d] = cap[d - 1];
        cap[d].shiftLeft(fanBits);
    }

    struct BigU {
        enum { NW = 20 }; // 1280 bits
        uint64_t w[NW]{};
        static BigU fromU64(uint64_t v) { BigU r; r.w[0] = v; return r; }
        static BigU shiftedU64(uint64_t v, size_t sh) {
            BigU r;
            size_t ws = sh / 64, bs = sh % 64;
            if (ws >= NW || (bs && ws + 1 >= NW)) throw runtime_error("BigU shift overflow");
            r.w[ws] = v << bs;
            if (bs) r.w[ws + 1] = v >> (64 - bs);
            return r;
        }
        bool operator==(const BigU& o) const { return memcmp(w, o.w, sizeof(w)) == 0; }
        bool operator<(const BigU& o) const {
            for (int i = NW - 1; i >= 0; --i) if (w[i] != o.w[i]) return w[i] < o.w[i];
            return false;
        }
        bool operator<=(const BigU& o) const { return !(o < *this); }
        bool operator>=(const BigU& o) const { return !(*this < o); }
        BigU operator+(const BigU& o) const {
            BigU r;
            unsigned __int128 c = 0;
            for (int i = 0; i < NW; ++i) {
                unsigned __int128 s = (unsigned __int128)w[i] + o.w[i] + c;
                r.w[i] = (uint64_t)s;
                c = s >> 64;
            }
            return r;
        }
        BigU& operator+=(const BigU& o) {
            unsigned __int128 c = 0;
            for (int i = 0; i < NW; ++i) {
                unsigned __int128 s = (unsigned __int128)w[i] + o.w[i] + c;
                w[i] = (uint64_t)s;
                c = s >> 64;
            }
            return *this;
        }
        BigU operator-(const BigU& o) const {
            BigU r;
            uint64_t borrow = 0;
            for (int i = 0; i < NW; ++i) {
                uint64_t a = w[i], b = o.w[i];
                uint64_t sub = a - b;
                uint64_t b1 = (a < b);
                uint64_t sub2 = sub - borrow;
                uint64_t b2 = (sub < borrow);
                r.w[i] = sub2;
                borrow = b1 | b2;
            }
            return r;
        }
        uint64_t low64() const { return w[0]; }
    };

    unsigned nt = max<unsigned>(1, thread::hardware_concurrency());
    size_t topCount = 0;
    vector<string> topBlocks;
    atomic<size_t> nextTi{0};
    atomic<size_t> framesBuilt{0};
    atomic<size_t> maxBuf{0};
    auto t0 = chrono::steady_clock::now();

    auto runTree = [&](const auto& startT, const auto& capT, auto makeU64, auto getLow64) {
        using IntT = decay_t<decltype(startT[0])>;
        struct Task { IntT a, end; };
        vector<Task> tasks;
        const IntT& totalT = startT[R];
        for (IntT a = makeU64(0); a < totalT;) {
            IntT left = totalT - a;
            IntT step = left < capT[depth] ? left : capT[depth];
            tasks.push_back({a, a + step});
            a += step;
        }
        topCount = tasks.size();
        topBlocks.assign(topCount, {});

        vector<thread> pool;
        for (unsigned tid = 0; tid < nt; ++tid) {
            pool.emplace_back([&]() {
                ZSTD_CCtx* cctxNode = ZSTD_createCCtx();
                ZSTD_CCtx* cctxLeaf = ZSTD_createCCtx();
                ZSTD_CCtx_setParameter(cctxNode, ZSTD_c_compressionLevel, lvl);
                ZSTD_CCtx_setParameter(cctxLeaf, ZSTD_c_compressionLevel, leafLvl);
                if (litMode >= 0) {
                    ZSTD_CCtx_setParameter(cctxNode, ZSTD_c_literalCompressionMode, litMode);
                    ZSTD_CCtx_setParameter(cctxLeaf, ZSTD_c_literalCompressionMode, litMode);
                }
                vector<char> zbuf(9000000);
                auto packInto = [&](const string& b, int useLvl, string& out, string* storeMemo) {
                    ZSTD_CCtx* ctx = (useLvl == leafLvl) ? cctxLeaf : cctxNode;
                    ZSTD_CCtx_reset(ctx, ZSTD_reset_session_only);
                    ZSTD_CCtx_setPledgedSrcSize(ctx, b.size());
                    size_t n = ZSTD_compress2(ctx, zbuf.data(), zbuf.size(), b.data(), b.size());
                    if (ZSTD_isError(n)) throw runtime_error(ZSTD_getErrorName(n));
                    if (n > (8u << 20)) throw runtime_error("compressed frame > 8 MiB");
                    out.append(zbuf.data(), n);
                    if (storeMemo) storeMemo->assign(zbuf.data(), n);
                };
                vector<string> memo(depth + 1);
                vector<size_t> owner(depth + 1, 0);
                vector<string> levelBuf(depth + 1);
                for (int lv = 1; lv <= depth; ++lv) levelBuf[lv].reserve(8192);
                size_t j = 0;
                auto page = [&](auto&& self, int level, const IntT& aIn, const IntT& end, string& out) -> void {
                    IntT a = aIn;
                    while (startT[j + 1] <= a) ++j;
                    bool uniform = ((end - a) == capT[level]) && (startT[j + 1] >= end);
                    if (uniform && owner[level] == j + 1) {
                        out.append(memo[level]);
                        return;
                    }
                    string& buf = levelBuf[level];
                    buf.clear();
                    if (level == 0) {
                        uint64_t ntot = getLow64(end - a);
                        buf.resize(ntot * 16);
                        size_t offset = 0;
                        while (a < end) {
                            while (startT[j + 1] <= a) ++j;
                            IntT lim = startT[j + 1] < end ? startT[j + 1] : end;
                            uint64_t n = getLow64(lim - a);
                            char* dest = buf.data() + offset;
                            memcpy(dest, rows[j].data(), 16);
                            for (size_t k = 1; k < n; k *= 2) memcpy(dest + 16 * k, dest, 16 * min(n - k, k));
                            offset += 16 * n;
                            a += makeU64(n);
                        }
                    } else {
                        const IntT& csub = capT[level - 1];
                        while (a < end) {
                            while (startT[j + 1] <= a) ++j;
                            IntT nextBoundary = a + csub;
                            if (end >= nextBoundary && startT[j + 1] >= nextBoundary) {
                                size_t pos0 = buf.size();
                                self(self, level - 1, a, nextBoundary, buf);
                                if (buf.size() > (8u << 20)) throw runtime_error("uncompressed node > 8 MiB");
                                size_t ulen = buf.size() - pos0;
                                a = nextBoundary;
                                while (a + csub <= end && startT[j + 1] >= a + csub) {
                                    if (buf.size() + ulen > (8u << 20)) throw runtime_error("uncompressed node > 8 MiB");
                                    buf.append(buf, pos0, ulen);
                                    a += csub;
                                }
                                continue;
                            }
                            IntT left = end - a;
                            IntT step = left < csub ? left : csub;
                            self(self, level - 1, a, a + step, buf);
                            if (buf.size() > (8u << 20)) throw runtime_error("uncompressed node > 8 MiB");
                            a += step;
                        }
                    }
                    size_t mx = maxBuf.load();
                    while (buf.size() > mx && !maxBuf.compare_exchange_weak(mx, buf.size())) {}
                    packInto(buf, level == 0 ? leafLvl : lvl, out, uniform ? &memo[level] : nullptr);
                    framesBuilt.fetch_add(1, memory_order_relaxed);
                    if (uniform) owner[level] = j + 1;
                };
                while (true) {
                    size_t ti = nextTi.fetch_add(1);
                    if (ti >= tasks.size()) break;
                    const IntT& a0 = tasks[ti].a;
                    const IntT& e0 = tasks[ti].end;
                    if (ti == 0 || a0 < startT[j] || a0 >= startT[j + 1]) {
                        auto it = upper_bound(startT.begin(), startT.end(), a0);
                        j = size_t(it - startT.begin()) - 1;
                    }
                    page(page, depth, a0, e0, topBlocks[ti]);
                }
                ZSTD_freeCCtx(cctxNode);
                ZSTD_freeCCtx(cctxLeaf);
            });
        }
        for (auto& th : pool) th.join();
    };

    if (cur.bits() <= 1200 && size_t(leafBits) + size_t(depth) * size_t(fanBits) < 1200) {
        vector<BigU> startU(R + 1);
        BigU cu;
        for (size_t i = 0; i < R; ++i) {
            uint64_t o1 = 0, o2 = 0;
            memcpy(&o1, raw.data() + i * 24, 8);
            if (i + 1 < R) memcpy(&o2, raw.data() + (i + 1) * 24, 8);
            else o2 = zenTotal;
            uint64_t rl = o2 - o1;
            startU[i] = cu;
            cu += (rl > 100) ? BigU::shiftedU64(rl, shiftScale) : BigU::fromU64(rl);
        }
        startU[R] = cu;
        if (cu.low64() != cur.w[0]) throw runtime_error("BigU low64 mismatch");
        vector<BigU> capU(depth + 1);
        for (int d = 0; d <= depth; ++d) capU[d] = BigU::shiftedU64(1, size_t(leafBits) + size_t(d) * size_t(fanBits));
        runTree(startU, capU, BigU::fromU64, [](const BigU& x) { return x.low64(); });
    } else {
        runTree(start, cap, [](uint64_t v) { return Count(v); }, [](const Count& x) { return x.sat64(); });
    }

    ofstream out(outPath, ios::binary);
    if (!out) throw runtime_error("cannot create " + outPath);
    out.write("GHX7BIG1", 8);
    uint8_t hdr[4] = { uint8_t(leafBits), uint8_t(fanBits), uint8_t(depth), 0 };
    out.write(reinterpret_cast<const char*>(hdr), 4);
    auto writeU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    writeU32(uint32_t(metaZ.size()));
    out.write(metaZ.data(), metaZ.size());
    uint64_t totalBytes = 12 + 4 + metaZ.size() + 4;
    for (const auto& blk : topBlocks) {
        writeU32(uint32_t(blk.size()));
        out.write(blk.data(), blk.size());
        totalBytes += 4 + blk.size();
    }
    writeU32(0);
    out.close();
    if (!out) throw runtime_error("write error on " + outPath);

    double sec = chrono::duration<double>(chrono::steady_clock::now() - t0).count();
    cout << "Encoded " << outPath << "\n"
         << "  notes=" << cur.str() << " (" << cur.bits() << " bits, ~" << cur.shown(18) << ")\n"
         << "  top=" << topCount << " L=2^" << leafBits << " F=2^" << fanBits << " D=" << depth
         << " lvl=" << lvl << " leafLvl=" << leafLvl << " lit=" << litMode << "\n"
         << "  frames=" << framesBuilt.load() << " maxBuf=" << maxBuf.load() << "B"
         << " fileBytes=" << totalBytes << " (" << (totalBytes / (1024.0 * 1024.0)) << " MiB / "
         << (totalBytes / 1000000.0) << " MB) time=" << sec << "s\n";
    return 0;
}
