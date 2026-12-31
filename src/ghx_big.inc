// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
// GHX7BIG1: arbitrary-precision (BigInt) nested Zstandard explicit record reader.

bool isBigGhx(Source& src) { return src.size() >= 12 && src.read(0, 8) == "GHX7BIG1"; }

void readBigGhx(Source& src, Whole& w, const ReadHooks* hooks, const PlaceSink* sink) {
    auto checkBig = [](bool ok, const char* msg) {
        if (!ok) bad(msg);
    };
    checkBig(src.size() >= 20, "GHX7BIG1 is too short");
    const std::string hdr = src.read(0, 12);
    checkBig(hdr.compare(0, 8, "GHX7BIG1") == 0, "not a GHX7BIG1 chart");
    const unsigned leafBits = static_cast<unsigned char>(hdr[8]);
    const unsigned fanBits = static_cast<unsigned char>(hdr[9]);
    const unsigned depth = static_cast<unsigned char>(hdr[10]);
    const unsigned reserved = static_cast<unsigned char>(hdr[11]);
    checkBig(leafBits >= 10 && leafBits <= 16, "GHX7BIG1 invalid leafBits");
    checkBig(fanBits >= 4 && fanBits <= 12, "GHX7BIG1 invalid fanBits");
    checkBig(depth <= 200 && reserved == 0, "GHX7BIG1 invalid tree header");

    struct DCtxGuard {
        ZSTD_DCtx* d = ZSTD_createDCtx();
        ~DCtxGuard() {
            if (d) ZSTD_freeDCtx(d);
        }
    };

    auto decomp = [&](ZSTD_DCtx* dctx, const char* data, size_t len, size_t maxOut) -> std::string {
        const unsigned long long fcs = ZSTD_getFrameContentSize(data, len);
        checkBig(fcs != ZSTD_CONTENTSIZE_ERROR && fcs != ZSTD_CONTENTSIZE_UNKNOWN, "GHX7BIG1 frame missing size");
        checkBig(fcs > 0 && fcs <= maxOut, "GHX7BIG1 frame size out of bounds");
        std::string out(size_t(fcs), '\0');
        const size_t got = ZSTD_decompressDCtx(dctx, out.data(), out.size(), data, len);
        checkBig(!ZSTD_isError(got) && got == fcs, "GHX7BIG1 Zstd frame is damaged");
        return out;
    };
    auto readU32 = [&](uint64_t at) -> uint32_t {
        checkBig(at <= src.size() && 4 <= src.size() - at, "GHX7BIG1 is cut short");
        const std::string b = src.read(at, 4);
        return get32(reinterpret_cast<const unsigned char*>(b.data()));
    };

    DCtxGuard mainDctx;
    checkBig(mainDctx.d != nullptr, "cannot allocate Zstd decoder");

    uint64_t pos = 12;
    const uint32_t metaLen = readU32(pos);
    pos += 4;
    checkBig(metaLen > 0 && metaLen <= kRawCap && metaLen <= src.size() - pos, "GHX7BIG1 bad metadata block");
    const std::string metaComp = src.read(pos, metaLen);
    pos += metaLen;
    const std::string metaJson = decomp(mainDctx.d, metaComp.data(), metaComp.size(), kRawCap);

    json::Document d;
    checkBig(d.parse(metaJson), "GHX7BIG1 metadata JSON is damaged");
    const auto& root = d.root();
    const auto* songV = d.get(root, "song");
    const auto* stageV = d.get(root, "stage");
    const auto* eventsV = d.get(root, "events");
    const auto* typesV = d.get(root, "types");
    const auto* secsV = d.get(root, "sections");
    const auto* startsV = d.get(root, "starts");
    checkBig(songV && stageV && secsV && secsV->type == json::Type::Array && d.size(*secsV) > 0,
             "GHX7BIG1 missing song/stage/sections");
    checkBig(startsV && startsV->type == json::Type::Array && d.size(*startsV) == d.size(*secsV) + 1,
             "GHX7BIG1 bad section starts");

    w = Whole{};
    w.version = 7;
    w.dir.version = 7;
    d.dump(*songV, w.song);
    d.dump(*stageV, w.stage);
    if (eventsV) d.dump(*eventsV, w.events);
    else w.events = "[]";
    if (typesV) d.dump(*typesV, w.types);
    else w.types = "[]";
    parsedTypes(w.types, w.typeNames);

    const size_t numSecs = d.size(*secsV);
    w.sections = "[";
    for (size_t i = 0; i < numSecs; ++i) {
        if (i) w.sections += ',';
        const auto& sec = d.at(*secsV, i);
        checkBig(sec.type == json::Type::Object, "GHX7BIG1 invalid section entry");
        w.sections += '{';
        bool hasNotes = false;
        for (size_t m = 0; m < d.size(sec); ++m) {
            if (m) w.sections += ',';
            const std::string_view key = d.keyAt(sec, m);
            json::Document::dumpString(key, w.sections);
            w.sections += ':';
            if (key == "sectionNotes") {
                hasNotes = true;
                w.sections += "[{\"__gh_stream\":" + std::to_string(i) + "}]";
            } else {
                d.dump(d.valAt(sec, m), w.sections);
            }
        }
        if (!hasNotes) {
            if (d.size(sec) > 0) w.sections += ',';
            w.sections += "\"sectionNotes\":[{\"__gh_stream\":" + std::to_string(i) + "}]";
        }
        w.sections += '}';
    }
    w.sections += ']';

    std::vector<Count> starts(numSecs + 1);
    for (size_t i = 0; i <= numSecs; ++i) {
        const auto& v = d.at(*startsV, i);
        if (v.type == json::Type::String) {
            checkBig(Count::parse(d.str(v), starts[i]), "GHX7BIG1 invalid decimal count in starts");
        } else if (v.type == json::Type::Number && std::isfinite(v.num) && v.num >= 0.0 && v.num <= 9007199254740991.0) {
            starts[i] = Count(uint64_t(v.num));
        } else {
            bad("GHX7BIG1 invalid start entry");
        }
        if (i == 0) checkBig(starts[0].isZero(), "GHX7BIG1 starts[0] must be 0");
        else checkBig(starts[i - 1] <= starts[i], "GHX7BIG1 starts must be non-decreasing");
    }
    const Count total = starts.back();
    checkBig(!total.isZero(), "GHX7BIG1 chart has zero notes");

    std::vector<Count> cap(depth + 1);
    cap[0] = Count(1);
    cap[0].shiftLeft(leafBits);
    for (unsigned lv = 1; lv <= depth; ++lv) {
        cap[lv] = cap[lv - 1];
        cap[lv].shiftLeft(fanBits);
    }

    struct TopBlock {
        uint64_t at = 0;
        uint32_t bytes = 0;
        Count count;
    };
    std::vector<TopBlock> tops;
    for (Count a(0); a < total;) {
        const Count left = total - a;
        const Count step = left < cap[depth] ? left : cap[depth];
        const uint32_t sz = readU32(pos);
        pos += 4;
        checkBig(sz > 0 && sz <= kRawCap && sz <= src.size() - pos, "GHX7BIG1 bad data block size");
        checkBig(tops.size() < 2000000, "GHX7BIG1 too many top blocks");
        if (!hooks && !sink) {
            checkBig(sz >= 4, "GHX7BIG1 block too small");
            const std::string mag = src.read(pos, 4);
            checkBig(get32(reinterpret_cast<const unsigned char*>(mag.data())) == 0xFD2FB528u,
                     "GHX7BIG1 block is not Zstd");
        }
        tops.push_back({pos, sz, step});
        pos += sz;
        a += step;
    }
    checkBig(pos + 4 == src.size() && readU32(pos) == 0, "GHX7BIG1 missing terminator or trailing bytes");

    w.dir.arrays = numSecs;
    w.dir.notes = total;
    w.dir.cells = tops.size();

    if (!hooks && !sink) return;

    struct BlockRun {
        Count len;
        std::array<char, 16> rec{};
    };
    struct BlockResult {
        bool valid = false;
        double firstT = 0, lastT = 0;
        Count totalDecoded;
        std::vector<BlockRun> runs;
    };

    std::vector<BlockResult> results(tops.size());
    std::atomic<size_t> nextBi{0};
    std::mutex srcMu;
    std::exception_ptr firstErr;
    const size_t maxChildren = size_t(1) << fanBits;
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const unsigned nt = unsigned(std::min<size_t>(tops.size(), hw));

    auto worker = [&]() {
        try {
            DCtxGuard dctx;
            checkBig(dctx.d != nullptr, "cannot allocate Zstd decoder");
            struct UniformMemo {
                bool valid = false;
                std::string zbytes;
                Count count;
                std::array<char, 16> rec{};
            };
            std::vector<UniformMemo> memo(depth + 1);
            std::string blkBuf;

            while (true) {
                const size_t bi = nextBi.fetch_add(1);
                if (bi >= tops.size()) break;
                const TopBlock& tb = tops[bi];
                blkBuf.resize(tb.bytes);
                {
                    std::lock_guard<std::mutex> lk(srcMu);
                    src.read(tb.at, blkBuf.data(), tb.bytes);
                }

                BlockResult res;
                double blockLastT = -std::numeric_limits<double>::infinity();
                auto emitBlockRun = [&](const Count& len, const std::array<char, 16>& rec, double t) {
                    if (!res.valid) {
                        res.valid = true;
                        res.firstT = t;
                    }
                    res.lastT = t;
                    if (res.runs.empty() || std::memcmp(res.runs.back().rec.data(), rec.data(), 16) != 0) {
                        checkBig(res.runs.size() < 2000000, "GHX7BIG1 too many runs in block");
                        res.runs.push_back({len, rec});
                    } else {
                        res.runs.back().len += len;
                    }
                    res.totalDecoded += len;
                };

                auto verifyNode = [&](auto&& self, unsigned level, const char* zdata, size_t zlen, const Count& expected,
                                      bool& outUniform, std::array<char, 16>& outUniformRec) -> void {
                    if (memo[level].valid && memo[level].count == expected &&
                        memo[level].zbytes.size() == zlen && std::memcmp(memo[level].zbytes.data(), zdata, zlen) == 0) {
                        double t = 0;
                        std::memcpy(&t, memo[level].rec.data(), 8);
                        checkBig(t >= blockLastT, "GHX7BIG1 non-monotonic note time");
                        blockLastT = t;
                        emitBlockRun(expected, memo[level].rec, t);
                        outUniform = true;
                        outUniformRec = memo[level].rec;
                        return;
                    }

                    const std::string dec = decomp(dctx.d, zdata, zlen, kRawCap);
                    if (level == 0) {
                        checkBig(expected <= cap[0] && dec.size() == expected.sat64() * 16ULL, "GHX7BIG1 leaf size mismatch");
                        const size_t n = size_t(expected.sat64());
                        bool allSame = (expected == cap[0]);
                        std::array<char, 16> firstRec{};
                        for (size_t i = 0; i < n;) {
                            const char* p = dec.data() + i * 16;
                            double t = 0;
                            float hold = 0;
                            std::memcpy(&t, p, 8);
                            const unsigned lane = static_cast<unsigned char>(p[8]);
                            std::memcpy(&hold, p + 9, 4);
                            const unsigned tp = static_cast<unsigned char>(p[13]);
                            const unsigned alt = static_cast<unsigned char>(p[14]);
                            const unsigned rbyte = static_cast<unsigned char>(p[15]);
                            checkBig(std::isfinite(t) && t >= blockLastT, "GHX7BIG1 non-monotonic or invalid time");
                            checkBig(std::isfinite(hold) && hold >= 0.0f, "GHX7BIG1 invalid hold length");
                            checkBig(rbyte == 0 && alt <= 1 && lane < unsigned(kNoteDataValues), "GHX7BIG1 invalid record field");
                            checkBig(tp == 0 || (tp <= w.typeNames.size() && alt == 0), "GHX7BIG1 invalid type/alt field");
                            blockLastT = t;
                            std::array<char, 16> curRec{};
                            std::memcpy(curRec.data(), p, 16);
                            if (i == 0) firstRec = curRec;
                            else if (allSame && std::memcmp(curRec.data(), firstRec.data(), 16) != 0) allSame = false;
                            size_t j = i + 1;
                            while (j < n && std::memcmp(dec.data() + j * 16, curRec.data(), 16) == 0) ++j;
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

                    size_t at = 0, children = 0;
                    Count rem = expected;
                    bool allUniform = (expected == cap[level]);
                    std::array<char, 16> commonRec{};
                    while (at < dec.size()) {
                        const size_t fs = ZSTD_findFrameCompressedSize(dec.data() + at, dec.size() - at);
                        checkBig(!ZSTD_isError(fs) && fs > 0 && fs <= dec.size() - at, "GHX7BIG1 corrupt nested frame");
                        checkBig(!rem.isZero() && children < maxChildren, "GHX7BIG1 child frame count out of bounds");
                        const Count c = rem < cap[level - 1] ? rem : cap[level - 1];
                        rem -= c;
                        bool cu = false;
                        std::array<char, 16> crec{};
                        self(self, level - 1, dec.data() + at, fs, c, cu, crec);
                        if (!cu) allUniform = false;
                        else if (children == 0) commonRec = crec;
                        else if (allUniform && std::memcmp(commonRec.data(), crec.data(), 16) != 0) allUniform = false;
                        at += fs;
                        ++children;
                    }
                    checkBig(rem.isZero(), "GHX7BIG1 nested child frames incomplete");
                    outUniform = allUniform;
                    if (allUniform) {
                        outUniformRec = commonRec;
                        memo[level].valid = true;
                        memo[level].zbytes.assign(zdata, zlen);
                        memo[level].count = expected;
                        memo[level].rec = commonRec;
                    }
                };

                bool u = false;
                std::array<char, 16> urec{};
                verifyNode(verifyNode, depth, blkBuf.data(), blkBuf.size(), tb.count, u, urec);
                checkBig(res.valid && res.totalDecoded == tb.count, "GHX7BIG1 block note count mismatch");
                results[bi] = std::move(res);
                if (hooks && hooks->frameNotes) {
                    std::lock_guard<std::mutex> lk(srcMu);
                    hooks->frameNotes(tb.count.sat64());
                }
            }
        } catch (...) {
            std::lock_guard<std::mutex> lk(srcMu);
            if (!firstErr) firstErr = std::current_exception();
        }
    };

    if (nt <= 1) {
        worker();
    } else {
        std::vector<std::thread> pool;
        pool.reserve(nt);
        for (unsigned i = 0; i < nt; ++i) pool.emplace_back(worker);
        for (auto& th : pool) th.join();
    }
    if (firstErr) std::rethrow_exception(firstErr);

    auto internChannel = [&](int lane, float hold, uint32_t tp, bool alt) -> uint32_t {
        Channel c;
        c.data = lane;
        c.lengthBits = floatBits(hold);
        c.type = tp;
        c.alt = alt;
        const auto k = c.key();
        for (uint32_t i = 0; i < w.channels.size(); ++i) {
            if (w.channels[i].key() == k) return i;
        }
        checkBig(w.channels.size() < kMaxChannels, "GHX7BIG1 too many channels");
        w.channels.push_back(c);
        return uint32_t(w.channels.size() - 1);
    };

    std::vector<PlaceRead> places;
    places.reserve(100000);
    Count decodedOrd(0);
    size_t curSec = 0;
    double prevLastT = -std::numeric_limits<double>::infinity();
    uint64_t currentRow = 0;
    bool hasRow = false;
    uint64_t prevSec = 0, prevKey = 0;

    for (size_t bi = 0; bi < results.size(); ++bi) {
        checkBig(results[bi].valid && results[bi].firstT >= prevLastT, "GHX7BIG1 cross-block timestamp decreased");
        prevLastT = results[bi].lastT;
        for (const BlockRun& br : results[bi].runs) {
            double t = 0;
            std::memcpy(&t, br.rec.data(), 8);
            const int lane = static_cast<unsigned char>(br.rec[8]);
            float hold = 0;
            std::memcpy(&hold, br.rec.data() + 9, 4);
            const uint32_t tp = static_cast<unsigned char>(br.rec[13]);
            const bool alt = br.rec[14] != 0;
            const uint32_t ch = internChannel(lane, hold, tp, alt);
            const uint64_t key = keyOf(t);

            Count rem = br.len;
            while (!rem.isZero()) {
                while (curSec + 1 < numSecs && !(decodedOrd < starts[curSec + 1])) ++curSec;
                const Count secLeft = starts[curSec + 1] - decodedOrd;
                const Count piece = rem < secLeft ? rem : secLeft;
                if (!hasRow || curSec != prevSec || key != prevKey) {
                    if (hasRow) ++currentRow;
                    hasRow = true;
                    prevSec = curSec;
                    prevKey = key;
                }
                if (!places.empty() && places.back().row == currentRow && places.back().ch == ch) {
                    places.back().n += piece;
                } else {
                    checkBig(places.size() < 64000000, "GHX7BIG1 too many places");
                    places.push_back(PlaceRead{currentRow, curSec, key, ch, piece});
                }
                decodedOrd += piece;
                rem -= piece;
            }
        }
        results[bi].runs.clear();
    }
    checkBig(decodedOrd == total, "GHX7BIG1 note count mismatch");

    w.dir.rows = hasRow ? currentRow + 1 : 0;
    w.dir.cells = places.size();
    if (hooks && hooks->directory) hooks->directory(w.dir);
    if (hooks && hooks->ready) hooks->ready(w);
    if (sink) {
        for (const PlaceRead& pr : places) (*sink)(pr);
    }
}
