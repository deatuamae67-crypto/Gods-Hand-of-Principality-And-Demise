// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
// Independent multithreaded verifier and 1-by-1 ordinal lookup for GHX7BIG1 charts.

#include <zstd.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "count.hpp"
#include "json.hpp"

using namespace std;
using gh::Count;

static void check(bool ok, const char* msg) {
    if (!ok) throw runtime_error(msg);
}

static uint32_t readU32(ifstream& in) {
    uint32_t v = 0;
    in.read(reinterpret_cast<char*>(&v), 4);
    check(bool(in), "unexpected EOF reading length");
    return v;
}

static string decompressFrame(ZSTD_DCtx* dctx, const char* data, size_t len, size_t maxOut) {
    unsigned long long fcs = ZSTD_getFrameContentSize(data, len);
    check(fcs != ZSTD_CONTENTSIZE_ERROR && fcs != ZSTD_CONTENTSIZE_UNKNOWN, "Zstd frame missing content size");
    check(fcs > 0 && fcs <= maxOut, "Zstd frame content size out of bounds");
    string out(size_t(fcs), '\0');
    size_t got = ZSTD_decompressDCtx(dctx, out.data(), out.size(), data, len);
    check(!ZSTD_isError(got) && got == fcs, "Zstd decompression failed");
    return out;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        cerr << "Usage: verify_big <file.ghx> [--abode] [--lookup-only] [--index <out.index>] [--lookup <decimal_ordinal>...]\n";
        return 1;
    }
    string path = argv[1];
    string indexOut;
    vector<string> lookups;
    bool checkAbode = false;
    bool lookupOnly = false;
    for (int i = 2; i < argc; ++i) {
        string a = argv[i];
        if (a == "--abode") checkAbode = true;
        else if (a == "--lookup-only") lookupOnly = true;
        else if (a == "--index" && i + 1 < argc) indexOut = argv[++i];
        else if (a == "--lookup" && i + 1 < argc) lookups.push_back(argv[++i]);
    }

    auto t0 = chrono::steady_clock::now();
    ifstream in(path, ios::binary | ios::ate);
    check(bool(in), "cannot open file");
    uint64_t fileSize = uint64_t(in.tellg());
    in.seekg(0);
    check(fileSize >= 20, "file too short");

    char magic[8];
    in.read(magic, 8);
    check(string_view(magic, 8) == "GHX7BIG1", "not GHX7BIG1");
    uint8_t hdr[4];
    in.read(reinterpret_cast<char*>(hdr), 4);
    int leafBits = hdr[0], fanBits = hdr[1], depth = hdr[2];
    check(leafBits >= 10 && leafBits <= 16, "invalid leafBits");
    check(fanBits >= 4 && fanBits <= 12, "invalid fanBits");
    check(depth <= 200 && hdr[3] == 0, "invalid depth/reserved");

    ZSTD_DCtx* mainDctx = ZSTD_createDCtx();

    uint32_t metaLen = readU32(in);
    check(metaLen > 0 && metaLen <= (8u << 20), "bad meta block length");
    string metaComp(metaLen, '\0');
    in.read(metaComp.data(), metaLen);
    check(bool(in), "truncated meta block");
    string metaJson = decompressFrame(mainDctx, metaComp.data(), metaComp.size(), 8u << 20);

    json::Document doc;
    string jerr;
    check(doc.parse(metaJson, &jerr), "invalid metadata JSON");
    const auto& root = doc.root();
    const auto* typesV = doc.get(root, "types");
    const auto* secsV = doc.get(root, "sections");
    const auto* startsV = doc.get(root, "starts");
    check(typesV && typesV->type == json::Type::Array, "missing types");
    check(secsV && secsV->type == json::Type::Array && doc.size(*secsV) > 0, "missing sections");
    check(startsV && startsV->type == json::Type::Array && doc.size(*startsV) == doc.size(*secsV) + 1, "bad starts array");

    size_t numTypes = doc.size(*typesV);
    size_t numSecs = doc.size(*secsV);
    vector<Count> starts(numSecs + 1);
    for (size_t i = 0; i <= numSecs; ++i) {
        const auto& v = doc.at(*startsV, i);
        check(v.type == json::Type::String && Count::parse(doc.str(v), starts[i]), "invalid BigInt start string");
        if (i == 0) check(starts[0].isZero(), "starts[0] != 0");
        else check(starts[i - 1] <= starts[i], "starts not monotonic");
    }
    Count total = starts.back();
    check(!total.isZero(), "total note count must be > 0");

    vector<Count> cap(depth + 1);
    cap[0] = Count(1);
    cap[0].shiftLeft(leafBits);
    for (int d = 1; d <= depth; ++d) {
        cap[d] = cap[d - 1];
        cap[d].shiftLeft(fanBits);
    }

    struct TopOffset { uint64_t filePos; uint32_t bytes; Count ord, count; };
    vector<TopOffset> tops;
    for (Count a(0); a < total;) {
        Count left = total - a;
        Count step = left < cap[depth] ? left : cap[depth];
        uint32_t sz = readU32(in);
        check(sz > 0 && sz <= (8u << 20), "invalid data block length");
        uint64_t fpos = uint64_t(in.tellg());
        tops.push_back({fpos, sz, a, step});
        in.seekg(sz, ios::cur);
        check(bool(in), "truncated data block");
        a += step;
    }
    uint32_t term = readU32(in);
    check(term == 0 && uint64_t(in.tellg()) == fileSize, "missing zero terminator or trailing bytes");

    struct BlockRun { Count len; array<char, 16> rec; };
    struct BlockResult {
        bool valid = false;
        double firstT = 0, lastT = 0;
        Count totalDecoded;
        vector<BlockRun> runs;
    };
    struct Run { Count ord; array<char, 16> rec; };
    vector<Run> runs;
    size_t spamRuns = 0, nonSpamRuns = 0;
    uint64_t nonSpamCount = 0;
    atomic<size_t> uniqueFramesDecomp{0}, memoHits{0};

    if (!lookupOnly) {
        vector<BlockResult> results(tops.size());
        atomic<size_t> nextBi{0};
        mutex errMu;
        exception_ptr firstErr;

        unsigned nt = min<unsigned>(tops.size(), max<unsigned>(1, thread::hardware_concurrency()));
        vector<thread> pool;
        for (unsigned tid = 0; tid < nt; ++tid) {
            pool.emplace_back([&]() {
                try {
                    ifstream tin(path, ios::binary);
                    check(bool(tin), "thread cannot open file");
                    ZSTD_DCtx* dctx = ZSTD_createDCtx();
                    struct UniformMemo {
                        bool valid = false;
                        string zbytes;
                        Count count;
                        array<char, 16> rec{};
                    };
                    vector<UniformMemo> memo(depth + 1);
                    string blkBuf;

                    while (true) {
                        size_t bi = nextBi.fetch_add(1);
                        if (bi >= tops.size()) break;
                        const TopOffset& tb = tops[bi];
                        blkBuf.resize(tb.bytes);
                        tin.seekg(tb.filePos);
                        tin.read(blkBuf.data(), tb.bytes);
                        check(bool(tin), "failed reading top block");

                        BlockResult res;
                        double blockLastT = -numeric_limits<double>::infinity();
                        auto emitBlockRun = [&](const Count& len, const array<char, 16>& rec, double t) {
                            if (!res.valid) {
                                res.valid = true;
                                res.firstT = t;
                            }
                            res.lastT = t;
                            if (res.runs.empty() || memcmp(res.runs.back().rec.data(), rec.data(), 16) != 0) {
                                res.runs.push_back({len, rec});
                            } else {
                                res.runs.back().len += len;
                            }
                            res.totalDecoded += len;
                        };

                        auto verifyNode = [&](auto&& self, int level, const char* zdata, size_t zlen, const Count& expected,
                                              bool& outUniform, array<char, 16>& outUniformRec) -> void {
                            if (memo[level].valid && memo[level].count == expected &&
                                memo[level].zbytes.size() == zlen && memcmp(memo[level].zbytes.data(), zdata, zlen) == 0) {
                                double t = 0;
                                memcpy(&t, memo[level].rec.data(), 8);
                                check(t >= blockLastT, "timestamp decreased across uniform memo");
                                blockLastT = t;
                                emitBlockRun(expected, memo[level].rec, t);
                                outUniform = true;
                                outUniformRec = memo[level].rec;
                                memoHits.fetch_add(1, memory_order_relaxed);
                                return;
                            }

                            string dec = decompressFrame(dctx, zdata, zlen, 8u << 20);
                            uniqueFramesDecomp.fetch_add(1, memory_order_relaxed);

                            if (level == 0) {
                                check(expected <= cap[0] && dec.size() == expected.sat64() * 16ULL, "leaf byte size mismatch");
                                size_t n = size_t(expected.sat64());
                                bool allSame = (expected == cap[0]);
                                array<char, 16> firstRec{};
                                for (size_t i = 0; i < n; ) {
                                    const char* p = dec.data() + i * 16;
                                    double t = 0; uint8_t lane = 0; float hold = 0; uint8_t tp = 0, alt = 0, rbyte = 0;
                                    memcpy(&t, p, 8);
                                    lane = uint8_t(p[8]);
                                    memcpy(&hold, p + 9, 4);
                                    tp = uint8_t(p[13]);
                                    alt = uint8_t(p[14]);
                                    rbyte = uint8_t(p[15]);
                                    check(isfinite(t) && t >= blockLastT, "non-monotonic or invalid note time");
                                    check(isfinite(hold) && hold >= 0.0f, "invalid hold length");
                                    check(rbyte == 0 && alt <= 1 && lane < 256, "invalid lane/alt/reserved byte");
                                    check(tp == 0 || (tp <= numTypes && alt == 0), "invalid note type/alt combination");
                                    blockLastT = t;
                                    array<char, 16> curRec{};
                                    memcpy(curRec.data(), p, 16);
                                    if (i == 0) firstRec = curRec;
                                    else if (allSame && memcmp(curRec.data(), firstRec.data(), 16) != 0) allSame = false;
                                    size_t j = i + 1;
                                    while (j < n && memcmp(dec.data() + j * 16, curRec.data(), 16) == 0) ++j;
                                    emitBlockRun(Count(uint64_t(j - i)), curRec, t);
                                    i = j;
                                }
                                outUniform = allSame;
                                if (allSame) {
                                    outUniformRec = firstRec;
                                    memo[0].valid = true;
                                    memo[0].zbytes.assign(zdata, zlen);
                                    memo[0].count = expected;
                                    memo[0].rec = firstRec;
                                }
                                return;
                            }

                            size_t pos = 0, children = 0, maxChildren = size_t(1) << fanBits;
                            Count rem = expected;
                            bool allChildrenUniform = (expected == cap[level]);
                            array<char, 16> commonRec{};
                            while (pos < dec.size()) {
                                size_t fs = ZSTD_findFrameCompressedSize(dec.data() + pos, dec.size() - pos);
                                check(!ZSTD_isError(fs) && fs > 0 && fs <= dec.size() - pos, "corrupt child Zstd frame");
                                check(!rem.isZero() && children < maxChildren, "too many child Zstd frames");
                                Count c = rem < cap[level - 1] ? rem : cap[level - 1];
                                rem -= c;
                                bool cu = false;
                                array<char, 16> crec{};
                                self(self, level - 1, dec.data() + pos, fs, c, cu, crec);
                                if (!cu) allChildrenUniform = false;
                                else if (children == 0) commonRec = crec;
                                else if (allChildrenUniform && memcmp(commonRec.data(), crec.data(), 16) != 0) allChildrenUniform = false;
                                pos += fs;
                                ++children;
                            }
                            check(rem.isZero(), "child frames do not cover expected count");
                            outUniform = allChildrenUniform;
                            if (allChildrenUniform) {
                                outUniformRec = commonRec;
                                memo[level].valid = true;
                                memo[level].zbytes.assign(zdata, zlen);
                                memo[level].count = expected;
                                memo[level].rec = commonRec;
                            }
                        };

                        bool u = false;
                        array<char, 16> urec{};
                        verifyNode(verifyNode, depth, blkBuf.data(), blkBuf.size(), tb.count, u, urec);
                        check(res.totalDecoded == tb.count && res.valid, "block decoded note count mismatch");
                        results[bi] = move(res);
                    }
                    ZSTD_freeDCtx(dctx);
                } catch (...) {
                    lock_guard<mutex> lk(errMu);
                    if (!firstErr) firstErr = current_exception();
                }
            });
        }
        for (auto& th : pool) th.join();
        if (firstErr) rethrow_exception(firstErr);

        runs.reserve(100000);
        Count decodedOrd(0);
        double prevLastT = -numeric_limits<double>::infinity();
        for (size_t bi = 0; bi < results.size(); ++bi) {
            check(results[bi].valid && results[bi].firstT >= prevLastT, "cross-block timestamp decreased");
            prevLastT = results[bi].lastT;
            for (const auto& br : results[bi].runs) {
                if (runs.empty() || memcmp(runs.back().rec.data(), br.rec.data(), 16) != 0) {
                    check(runs.size() < 2000000, "too many distinct runs");
                    runs.push_back({decodedOrd, br.rec});
                }
                decodedOrd += br.len;
            }
            results[bi].runs.clear();
        }
        check(decodedOrd == total, "decoded total mismatch");

        size_t sec = 0;
        for (size_t i = 0; i < runs.size(); ++i) {
            const Count& rStart = runs[i].ord;
            const Count& rEnd = (i + 1 < runs.size()) ? runs[i + 1].ord : total;
            Count len = rEnd - rStart;
            while (sec < numSecs && !(rStart < starts[sec + 1])) ++sec;
            if (checkAbode) check(rEnd <= starts[sec + 1], "run crosses section boundary");
            if (len <= Count(100)) {
                ++nonSpamRuns;
                nonSpamCount += len.sat64();
            } else {
                ++spamRuns;
                if (checkAbode) check((sec >= 128 && sec <= 223) || (sec >= 384 && sec <= 447), "spam run outside spam section");
            }
        }

        if (!indexOut.empty()) {
            ofstream iout(indexOut, ios::binary);
            for (const auto& r : runs) {
                string s = r.ord.str();
                uint32_t sl = uint32_t(s.size());
                iout.write(reinterpret_cast<const char*>(&sl), 4);
                iout.write(s.data(), sl);
                iout.write(r.rec.data(), 16);
            }
        }
    }

    for (const string& lookupStr : lookups) {
        Count target;
        check(Count::parse(lookupStr, target) && target < total, "lookup ordinal out of range");
        size_t lo = 0, hi = tops.size() - 1;
        while (lo < hi) {
            size_t mid = (lo + hi + 1) / 2;
            if (tops[mid].ord <= target) lo = mid;
            else hi = mid - 1;
        }
        in.clear();
        in.seekg(tops[lo].filePos);
        string curFrame(tops[lo].bytes, '\0');
        in.read(curFrame.data(), tops[lo].bytes);
        Count rel = target - tops[lo].ord;
        for (int lv = depth; lv >= 1; --lv) {
            string dec = decompressFrame(mainDctx, curFrame.data(), curFrame.size(), 8u << 20);
            size_t pos = 0;
            while (pos < dec.size()) {
                size_t fs = ZSTD_findFrameCompressedSize(dec.data() + pos, dec.size() - pos);
                check(!ZSTD_isError(fs) && fs > 0 && fs <= dec.size() - pos, "lookup corrupt child");
                if (rel < cap[lv - 1]) {
                    curFrame.assign(dec.data() + pos, fs);
                    break;
                }
                rel -= cap[lv - 1];
                pos += fs;
            }
        }
        string leaf = decompressFrame(mainDctx, curFrame.data(), curFrame.size(), 8u << 20);
        uint64_t slot = rel.sat64();
        check((slot + 1) * 16 <= leaf.size(), "lookup leaf slot out of range");
        const char* p = leaf.data() + slot * 16;
        double t = 0; float hold = 0;
        memcpy(&t, p, 8);
        memcpy(&hold, p + 9, 4);
        if (!lookupOnly) {
            size_t rlo = 0, rhi = runs.size() - 1;
            while (rlo < rhi) {
                size_t mid = (rlo + rhi + 1) / 2;
                if (runs[mid].ord <= target) rlo = mid;
                else rhi = mid - 1;
            }
            check(memcmp(p, runs[rlo].rec.data(), 16) == 0, "1-by-1 tree lookup disagreed with verified stream");
        }
        cout << "  lookup[" << lookupStr << "] OK: time=" << t << " lane=" << int(uint8_t(p[8]))
             << " hold=" << hold << " type=" << int(uint8_t(p[13])) << " alt=" << int(uint8_t(p[14])) << "\n";
    }

    ZSTD_freeDCtx(mainDctx);
    double secT = chrono::duration<double>(chrono::steady_clock::now() - t0).count();
    if (!lookupOnly) {
        cout << "VERIFIED OK: " << path << "\n"
             << "  notes=" << total.str() << " (" << total.bits() << " bits, ~" << total.shown(18) << ")\n"
             << "  runs=" << runs.size() << " (spam=" << spamRuns << ", nonSpam=" << nonSpamRuns
             << ", nonSpamNotes=" << nonSpamCount << ")\n"
             << "  uniqueFramesDecompressed=" << uniqueFramesDecomp.load() << " memoHits=" << memoHits.load()
             << " time=" << secT << "s\n";
    }
    return 0;
}
