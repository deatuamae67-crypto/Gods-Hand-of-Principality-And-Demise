// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "audio_decode.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "audio.hpp"
#include "media_files.hpp"
#include "system_media.hpp"
#include "vfs.hpp"

// The decoders compiled into raylib (raudio.c): only their declarations here.
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#include "dr_mp3.h"
#include "dr_wav.h"
#include "dr_flac.h"
// QOA and the trackers (XM, MOD), compiled into raudio.c (issue #219).
// jar_xm.h defines functions in its header part (and is C only), so only
// the few it exports that are used here are declared.
#include "jar_mod.h"
#include "qoa.h"
extern "C" {
typedef struct jar_xm_context_s jar_xm_context_t;
int jar_xm_create_context_safe(jar_xm_context_t** ctx, const char* moddata, size_t moddata_length, uint32_t rate);
void jar_xm_free_context(jar_xm_context_t* ctx);
void jar_xm_generate_samples(jar_xm_context_t* ctx, float* output, size_t numsamples);
uint64_t jar_xm_get_remaining_samples(jar_xm_context_t* ctx);
void jar_xm_reset(jar_xm_context_t* ctx);
}

namespace gh {

namespace {

constexpr uint64_t kRate = 44100;

// ------------------------------------------------------------- sources --
// A decoder of one file: interleaved float frames at the file's own rate,
// full scale at 1 and past it where the file goes (issue #165: an Ogg Vorbis
// file mastered past 0 dBFS keeps those peaks; 16-bit decoding cut them off).
// The files are opened here and handed to the decoders: inside raylib,
// fopen() on Android only looks in the APK, and the mods are outside it.

FILE* openRead(const std::string& path) { return std::fopen(path.c_str(), "rb"); }

bool seek64(FILE* f, uint64_t pos) {
#if defined(_WIN32)
    return _fseeki64(f, (long long)pos, SEEK_SET) == 0;
#else
    return fseeko(f, off_t(pos), SEEK_SET) == 0;
#endif
}

// A song's file as the decoders read it (2.9.1: a mod read inside its zips):
// the file on the disk, the zip that holds it stored (pack zips store their
// audio) from where it starts there, or a deflated one unpacked in memory.
struct In {
    FILE* f = nullptr;
    uint64_t base = 0, size = 0, pos = 0;
    std::string mem;
    bool inMem = false;
    ~In() {
        if (f) std::fclose(f);
    }
    bool open(const std::string& path) {
        if (!vfs::inZip(path)) {
            f = openRead(path);
            if (!f) return false;
            uint64_t n = 0;
            vfs::fileSize(path, n);
            size = n;
            return true;
        }
        vfs::Slice sl;
        if (vfs::slice(path, sl)) {
            f = openRead(sl.file);
            base = sl.offset;
            size = sl.size;
            return f && seek64(f, base);
        }
        inMem = vfs::read(path, mem, uint64_t(1) << 30);
        size = mem.size();
        return inMem;
    }
    size_t read(void* out, size_t n) {
        n = size_t(std::min<uint64_t>(n, size > pos ? size - pos : 0));
        if (inMem) std::memcpy(out, mem.data() + pos, n);
        else n = std::fread(out, 1, n, f);
        pos += n;
        return n;
    }
    bool seekTo(uint64_t to) {
        if (to > size) return false;
        if (!inMem && !seek64(f, base + to)) return false;
        pos = to;
        return true;
    }
    bool seek(int offset, bool fromCurrent) {
        const int64_t to = (fromCurrent ? int64_t(pos) : 0) + offset;
        if (to < 0 || uint64_t(to) > size) return false;
        if (!inMem && !seek64(f, base + uint64_t(to))) return false;
        pos = uint64_t(to);
        return true;
    }
};

bool seekFile(void* u, int offset, bool fromCurrent) { return static_cast<In*>(u)->seek(offset, fromCurrent); }

size_t readFile(void* u, void* out, size_t n) { return static_cast<In*>(u)->read(out, n); }

struct Source {
    unsigned rate = 0, channels = 0;
    uint64_t frames = 0;
    virtual ~Source() = default;
    virtual size_t read(float* out, size_t n) = 0;
    virtual bool seek(uint64_t frame) = 0;
};

struct OggSource final : Source {
    stb_vorbis* v = nullptr;
    std::string mem;  // a deflated entry of a mod's zip, unpacked
    ~OggSource() override {
        if (v) stb_vorbis_close(v);
    }
    bool open(const std::string& path) {
        int e = 0;
        vfs::Slice sl;
        if (!vfs::inZip(path)) {
            FILE* f = openRead(path);
            if (!f) return false;
            v = stb_vorbis_open_file(f, 1, &e, nullptr);  // closes f when done (or on failure)
        } else if (vfs::slice(path, sl) && sl.offset + sl.size <= 0xFFFFFFFFull) {
            FILE* f = openRead(sl.file);  // stored in its zip: read there
            if (!f) return false;
            if (!seek64(f, sl.offset)) {
                std::fclose(f);
                return false;
            }
            v = stb_vorbis_open_file_section(f, 1, &e, nullptr, unsigned(sl.size));
        } else {
            if (!vfs::read(path, mem, uint64_t(1) << 30) || mem.size() > 0x7FFFFFFF) return false;
            v = stb_vorbis_open_memory(reinterpret_cast<const unsigned char*>(mem.data()), int(mem.size()), &e, nullptr);
        }
        if (!v) return false;
        const stb_vorbis_info info = stb_vorbis_get_info(v);
        rate = info.sample_rate;
        channels = unsigned(std::max(0, info.channels));
        frames = stb_vorbis_stream_length_in_samples(v);
        return rate > 0 && channels > 0 && frames > 0;
    }
    size_t read(float* out, size_t n) override {
        size_t got = 0;
        while (got < n) {
            const size_t want = std::min<size_t>(n - got, size_t(1) << 20);
            const int k = stb_vorbis_get_samples_float_interleaved(v, int(channels), out + got * channels,
                                                                   int(want * channels));
            if (k <= 0) break;
            got += size_t(k);
        }
        return got;
    }
    bool seek(uint64_t f) override { return f <= 0xFFFFFFFFull && stb_vorbis_seek(v, unsigned(f)) != 0; }
};

struct Mp3Source final : Source {
    drmp3 m{};
    In in;
    bool ok = false;
    ~Mp3Source() override {
        if (ok) drmp3_uninit(&m);
    }
    static size_t onRead(void* u, void* out, size_t n) { return readFile(u, out, n); }
    static drmp3_bool32 onSeek(void* u, int offset, drmp3_seek_origin o) {
        return seekFile(u, offset, o == drmp3_seek_origin_current) ? 1 : 0;
    }
    bool open(const std::string& path) {
        if (!in.open(path) || !drmp3_init(&m, onRead, onSeek, &in, nullptr)) return false;
        ok = true;
        rate = m.sampleRate;
        channels = m.channels;
        frames = drmp3_get_pcm_frame_count(&m);  // walks the frame headers
        drmp3_seek_to_pcm_frame(&m, 0);
        return rate > 0 && channels > 0 && frames > 0;
    }
    size_t read(float* out, size_t n) override { return size_t(drmp3_read_pcm_frames_f32(&m, n, out)); }
    bool seek(uint64_t f) override { return drmp3_seek_to_pcm_frame(&m, f) != 0; }
};

struct WavSource final : Source {
    drwav w{};
    In in;
    bool ok = false;
    ~WavSource() override {
        if (ok) drwav_uninit(&w);
    }
    static size_t onRead(void* u, void* out, size_t n) { return readFile(u, out, n); }
    static drwav_bool32 onSeek(void* u, int offset, drwav_seek_origin o) {
        return seekFile(u, offset, o == drwav_seek_origin_current) ? 1 : 0;
    }
    bool open(const std::string& path) {
        if (!in.open(path) || !drwav_init(&w, onRead, onSeek, &in, nullptr)) return false;
        ok = true;
        rate = w.sampleRate;
        channels = w.channels;
        frames = w.totalPCMFrameCount;
        return rate > 0 && channels > 0 && frames > 0;
    }
    size_t read(float* out, size_t n) override { return size_t(drwav_read_pcm_frames_f32(&w, n, out)); }
    bool seek(uint64_t f) override { return drwav_seek_to_pcm_frame(&w, f) != 0; }
};

// FLAC (3.0.1, as R-Slice plays a song's Inst and Voices in it), native or in
// an Ogg stream: raylib's dr_flac, compiled into raudio.c for the game.
struct FlacSource final : Source {
    drflac* fl = nullptr;
    In in;
    ~FlacSource() override {
        if (fl) drflac_close(fl);
    }
    static size_t onRead(void* u, void* out, size_t n) { return readFile(u, out, n); }
    static drflac_bool32 onSeek(void* u, int offset, drflac_seek_origin o) {
        return seekFile(u, offset, o == drflac_seek_origin_current) ? 1 : 0;
    }
    bool open(const std::string& path) {
        if (!in.open(path) || !(fl = drflac_open(onRead, onSeek, &in, nullptr))) return false;
        rate = fl->sampleRate;
        channels = fl->channels;
        frames = fl->totalPCMFrameCount;  // 0 when the stream does not say: refused
        return rate > 0 && channels > 0 && frames > 0;
    }
    size_t read(float* out, size_t n) override { return size_t(drflac_read_pcm_frames_f32(fl, n, out)); }
    bool seek(uint64_t f) override { return drflac_seek_to_pcm_frame(fl, f) != 0; }
};

// QOA (issue #219): raylib's decoder, a frame of 5120 samples at a time;
// every frame but the last is the same size, so a seek goes straight there.
struct QoaSource final : Source {
    In in;
    qoa_desc q{};
    uint64_t frameBytes = 0, pos = 0, have = ~0ull;  // `have`: the first sample the decoded frame holds
    unsigned haveLen = 0;
    std::vector<unsigned char> buf;
    std::vector<short> pcm;
    bool open(const std::string& path) {
        unsigned char h[QOA_MIN_FILESIZE];
        if (!in.open(path) || in.read(h, sizeof h) != sizeof h || !qoa_decode_header(h, int(sizeof h), &q)) return false;
        if (q.channels == 0 || q.channels > QOA_MAX_CHANNELS || q.samplerate == 0 || q.samples == 0) return false;
        rate = q.samplerate;
        channels = q.channels;
        frames = q.samples;
        frameBytes = qoa_max_frame_size(&q);
        buf.resize(size_t(frameBytes));
        pcm.resize(size_t(QOA_FRAME_LEN) * channels);
        return true;
    }
    bool frameAt(uint64_t sample) {
        const uint64_t fi = sample / QOA_FRAME_LEN;
        if (have == fi * QOA_FRAME_LEN) return true;
        have = ~0ull;
        if (!in.seekTo(8 + fi * frameBytes)) return false;
        const size_t got = in.read(buf.data(), buf.size());
        unsigned len = 0;
        if (!got || !qoa_decode_frame(buf.data(), unsigned(got), &q, pcm.data(), &len) || len == 0) return false;
        have = fi * QOA_FRAME_LEN;
        haveLen = len;
        return true;
    }
    size_t read(float* out, size_t n) override {
        size_t got = 0;
        while (got < n && pos < frames && frameAt(pos)) {
            const size_t from = size_t(pos - have);
            if (from >= haveLen) break;
            const size_t k = std::min<size_t>(n - got, haveLen - from);
            const short* s = pcm.data() + from * channels;
            for (size_t i = 0; i < k * channels; ++i) out[got * channels + i] = float(s[i]) * (1.0f / 32768.0f);
            got += k;
            pos += k;
        }
        return got;
    }
    bool seek(uint64_t f) override {
        pos = f;
        return f <= frames;
    }
};

// Tracker songs (issue #219): XM and MOD, played by raylib's jar_xm and
// jar_mod (stereo); a seek back plays from the start up to there.
struct XmSource final : Source {
    jar_xm_context_t* ctx = nullptr;
    uint64_t pos = 0;
    ~XmSource() override {
        if (ctx) jar_xm_free_context(ctx);
    }
    bool open(const std::string& path) {
        std::string data;
        if (!vfs::read(path, data, uint64_t(64) << 20)) return false;
        if (jar_xm_create_context_safe(&ctx, data.data(), data.size(), 44100) != 0) {
            ctx = nullptr;
            return false;
        }
        frames = jar_xm_get_remaining_samples(ctx);  // once through the song
        jar_xm_reset(ctx);
        rate = 44100;
        channels = 2;
        return frames > 0;
    }
    size_t read(float* out, size_t n) override {
        n = size_t(std::min<uint64_t>(n, frames > pos ? frames - pos : 0));
        if (n) jar_xm_generate_samples(ctx, out, n);
        pos += n;
        return n;
    }
    bool seek(uint64_t f) override {
        if (f < pos) {
            jar_xm_reset(ctx);
            pos = 0;
        }
        std::vector<float> skip(8192);
        while (pos < f) {
            const size_t k = size_t(std::min<uint64_t>(4096, f - pos));
            jar_xm_generate_samples(ctx, skip.data(), k);
            pos += k;
        }
        return true;
    }
};

struct ModSource final : Source {
    std::unique_ptr<jar_mod_context_t> ctx = std::make_unique<jar_mod_context_t>();
    bool loaded = false;
    uint64_t pos = 0;
    std::vector<short> tmp;
    ~ModSource() override {
        if (loaded) jar_mod_unload(ctx.get());
    }
    bool open(const std::string& path) {
        const std::string local = vfs::openable(path);  // jar_mod reads files by name
        if (local.empty() || !jar_mod_init(ctx.get())) return false;
        loaded = jar_mod_load_file(ctx.get(), local.c_str()) != 0;
        if (!loaded) return false;
        frames = jar_mod_max_samples(ctx.get());
        rate = 48000;  // jar_mod's own
        channels = 2;
        return frames > 0;
    }
    size_t read(float* out, size_t n) override {
        n = size_t(std::min<uint64_t>(n, frames > pos ? frames - pos : 0));
        size_t done = 0;
        while (done < n) {
            const size_t k = std::min<size_t>(n - done, 4096);
            tmp.resize(k * 2);
            jar_mod_fillbuffer(ctx.get(), tmp.data(), k, nullptr);
            for (size_t i = 0; i < k * 2; ++i) out[done * 2 + i] = float(tmp[i]) * (1.0f / 32768.0f);
            done += k;
        }
        pos += n;
        return n;
    }
    bool seek(uint64_t f) override {
        if (f < pos) {
            jar_mod_seek_start(ctx.get());
            pos = 0;
        }
        while (pos < f) {
            const size_t k = size_t(std::min<uint64_t>(4096, f - pos));
            tmp.resize(k * 2);
            jar_mod_fillbuffer(ctx.get(), tmp.data(), k, nullptr);
            pos += k;
        }
        return true;
    }
};

// What the system decodes (issue #219): Android's MediaCodec, Windows' Media
// Foundation - AAC, M4A, Opus, WMA and the sound of videos.
struct SysSource final : Source {
    std::unique_ptr<sysmedia::AudioReader> r;
    bool open(const std::string& path) {
        r = sysmedia::openAudio(path);
        if (!r) return false;
        rate = r->rate;
        channels = r->channels;
        frames = r->frames;
        return rate > 0 && channels > 0 && frames > 0;
    }
    size_t read(float* out, size_t n) override { return r->read(out, n); }
    bool seek(uint64_t f) override { return r->seek(f); }
};

std::mutex g_convertMtx;
std::function<std::string(const std::string&)> g_convert;

template <class T> std::unique_ptr<Source> tryOpen(const std::string& path) {
    auto s = std::make_unique<T>();
    if (!s->open(path)) return nullptr;
    return s;
}

bool endsWithNoCase(const std::string& s, const char* ext) {
    const size_t n = std::strlen(ext);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (std::tolower((unsigned char)s[s.size() - n + i]) != ext[i]) return false;
    return true;
}

// By the file's first bytes (mods name files anything): Ogg Vorbis, WAV,
// AIFF, MP3, FLAC, QOA, XM; MOD by its name.
std::unique_ptr<Source> openNative(const std::string& path) {
    unsigned char h[20] = {};
    std::string head;  // a mod's file read inside its zip too
    if (!vfs::readHead(path, head, sizeof h)) return nullptr;
    const size_t n = head.size();
    std::memcpy(h, head.data(), n);
    if (n < 4) return nullptr;
    if (!std::memcmp(h, "OggS", 4)) {  // Vorbis, or FLAC in Ogg (Opus: the system's decoder or ffmpeg)
        if (auto s = tryOpen<OggSource>(path)) return s;
        return tryOpen<FlacSource>(path);
    }
    if (!std::memcmp(h, "fLaC", 4)) return tryOpen<FlacSource>(path);
    if (!std::memcmp(h, "RIFF", 4) || !std::memcmp(h, "RIFX", 4) || !std::memcmp(h, "RF64", 4) || !std::memcmp(h, "riff", 4) ||
        (!std::memcmp(h, "FORM", 4) && n >= 12 && (!std::memcmp(h + 8, "AIFF", 4) || !std::memcmp(h + 8, "AIFC", 4))))
        return tryOpen<WavSource>(path);  // (dr_wav reads AIFF and AIFF-C too)
    if (!std::memcmp(h, "qoaf", 4)) return tryOpen<QoaSource>(path);
    if (n >= 17 && !std::memcmp(h, "Extended Module: ", 17)) return tryOpen<XmSource>(path);
    if (endsWithNoCase(path, ".mod")) return tryOpen<ModSource>(path);
    if (!std::memcmp(h, "ID3", 3) || (h[0] == 0xFF && (h[1] & 0xE0) == 0xE0 && (h[1] & 0x06) != 0) || endsWithNoCase(path, ".mp3"))
        return tryOpen<Mp3Source>(path);
    return nullptr;
}

// The game's decoders, then the system's (Android, Windows), then a copy
// converted by the game's converter (ffmpeg on computers: issue #219).
std::unique_ptr<Source> openSource(const std::string& path) {
    if (auto s = openNative(path)) return s;
    if (sysmedia::available())
        if (auto s = tryOpen<SysSource>(path)) return s;
    std::function<std::string(const std::string&)> convert;
    {
        std::lock_guard<std::mutex> lk(g_convertMtx);
        convert = g_convert;
    }
    if (convert && mediaKindOf(path) != MediaKind::None) {
        const std::string copy = convert(path);
        if (!copy.empty() && copy != path) return openNative(copy);
    }
    return nullptr;
}

// ----------------------------------------------------------- converter --
// Frames of a source at 44.1 kHz (linear interpolation, as the game's mixer
// does), mono kept mono and anything wider taken as its first two channels.
// Floats, as the source gives them: toInt16() and toBlock() make 16-bit of them.

class Converter {
public:
    explicit Converter(std::unique_ptr<Source> s) : src_(std::move(s)) {
        inCh_ = src_->channels;
        outCh_ = inCh_ == 1 ? 1 : 2;
        total_ = src_->rate == kRate ? src_->frames : (src_->frames * kRate + src_->rate - 1) / src_->rate;
        buf_.resize(kChunk * inCh_);
    }
    int channels() const { return int(outCh_); }
    uint64_t total() const { return total_; }

    // Output frames [first, first + count): past the end of the file, silence.
    void decode(uint64_t first, size_t count, float* dst) {
        if (src_->rate == kRate) direct(first, count, dst);
        else resample(first, count, dst);
    }

private:
    static constexpr size_t kChunk = 8192;

    void put(const float* in, size_t frames, float* out) const {
        if (inCh_ == outCh_) {
            std::memcpy(out, in, frames * outCh_ * sizeof(float));
            return;
        }
        for (size_t f = 0; f < frames; ++f) {
            out[2 * f] = in[f * inCh_];
            out[2 * f + 1] = in[f * inCh_ + 1];
        }
    }

    void direct(uint64_t first, size_t count, float* dst) {
        if (pos_ != first) {
            bufLen_ = 0;
            if (first >= src_->frames || !src_->seek(first)) {
                std::fill(dst, dst + count * outCh_, 0.0f);
                pos_ = ~0ull;
                return;
            }
            pos_ = first;
        }
        while (count > 0) {
            const size_t n = std::min(count, kChunk);
            const size_t got = src_->read(buf_.data(), n);
            put(buf_.data(), got, dst);
            dst += got * outCh_;
            count -= got;
            pos_ += got;
            if (got < n) {  // the file ends early
                std::fill(dst, dst + count * outCh_, 0.0f);
                pos_ = ~0ull;
                return;
            }
        }
    }

    // Makes input frames i and i + 1 (when the file has it) readable in buf_:
    // reading on continues the file (keeping frame i), anything else seeks.
    bool load(uint64_t i) {
        if (i >= src_->frames) return false;
        const uint64_t need = std::min(i + 2, src_->frames), end = bufStart_ + bufLen_;
        if (i >= bufStart_ && need <= end) return true;
        if (pos_ == end && i >= bufStart_ && i <= end && end - i < kChunk) {
            const size_t keep = size_t(end - i);
            std::memmove(buf_.data(), buf_.data() + (i - bufStart_) * inCh_, keep * inCh_ * sizeof(float));
            bufStart_ = i;
            bufLen_ = keep;
        } else if (pos_ == end && i > end && i - end < kChunk / 2) {
            bufStart_ = end;  // a few frames ahead: read through them
            bufLen_ = 0;
        } else {
            if (!src_->seek(i)) return false;
            pos_ = bufStart_ = i;
            bufLen_ = 0;
        }
        const size_t got = src_->read(buf_.data() + bufLen_ * inCh_, kChunk - bufLen_);
        pos_ += got;
        bufLen_ += got;
        return i >= bufStart_ && i < bufStart_ + bufLen_;
    }

    void resample(uint64_t first, size_t count, float* dst) {
        const uint64_t rate = src_->rate;
        for (size_t k = 0; k < count; ++k) {
            const uint64_t num = (first + k) * rate;
            const uint64_t i = num / kRate;
            const float fr = float(num % kRate) / float(kRate);
            if (!load(i)) {
                std::fill(dst + k * outCh_, dst + count * outCh_, 0.0f);
                return;
            }
            const float* a = buf_.data() + (i - bufStart_) * inCh_;
            const float* b = i + 1 < bufStart_ + bufLen_ ? a + inCh_ : a;
            for (unsigned c = 0; c < outCh_; ++c) dst[k * outCh_ + c] = a[c] + (b[c] - a[c]) * fr;
        }
    }

    std::unique_ptr<Source> src_;
    unsigned inCh_ = 2, outCh_ = 2;
    uint64_t total_ = 0;
    std::vector<float> buf_;
    uint64_t bufStart_ = 0, pos_ = 0;  // buf_ holds input frames [bufStart_, bufStart_ + bufLen_); pos_: the source's next
    size_t bufLen_ = 0;
};

// ---------------------------------------------------------- to 16-bit --

// One sample to 16-bit at `scale` (32768 / 2^shift), rounded, cut off at full scale.
inline int16_t quantize(float x, float scale) {
    float y = x * scale;
    y = y > -32768.0f ? y : -32768.0f;  // a NaN too
    y = y < 32767.0f ? y : 32767.0f;
    return int16_t(int(y + (y >= 0.0f ? 0.5f : -0.5f)));
}

// As a 16-bit file holds them: cut off at full scale.
void toInt16(const float* in, size_t n, int16_t* out) {
    for (size_t i = 0; i < n; ++i) out[i] = quantize(in[i], 32768.0f);
}

// The smallest shift (up to kMaxShift) whose block holds the loudest sample.
int blockShift(const float* in, size_t n) {
    float m = 0.0f;
    for (size_t i = 0; i < n; ++i) m = std::max(m, std::fabs(in[i]));
    int k = 0;
    while (k < PcmStream::kMaxShift && m > float(1 << k)) ++k;
    return k;
}

// A stream's block: 16-bit at 1 / 2^shift (PcmStream::newBlock).
int16_t* toBlock(const float* in, size_t n) {
    const int shift = blockShift(in, n);
    int16_t* p = PcmStream::newBlock(n, shift);
    const float scale = 32768.0f / float(1 << shift);
    for (size_t i = 0; i < n; ++i) p[i] = quantize(in[i], scale);
    return p;
}

// -------------------------------------------------------------- threads --

std::atomic<int> g_live{0};
std::atomic<bool> g_stop{false};
std::atomic<unsigned> g_readers{0};  // odd while an audio callback reads blocks

// Waits for the audio callback running now (if any) to end.
void waitForReaders() {
    const unsigned s = g_readers.load(std::memory_order_seq_cst);
    if (!(s & 1u)) return;
    for (int i = 0; i < 5000 && g_readers.load(std::memory_order_seq_cst) == s; ++i)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
}

// The blocks kept at holdPos ([first, last) or an empty range).
void holdRange(const PcmStream& s, size_t& first, size_t& last) {
    const size_t h = s.holdPos.load(std::memory_order_relaxed);
    first = last = 0;
    if (h == ~size_t(0) || h >= s.total) return;
    first = h / PcmStream::kBlockFrames;
    last = std::min(s.blocks, first + PcmStream::kHoldBlocks);
}

// A long track keeps the blocks around the play position (and at holdPos):
// the others go.
void evictFar(PcmStream& s, size_t pb, size_t end, std::vector<int16_t*>& doomed) {
    if (s.inMemory.load(std::memory_order_relaxed) <
        PcmStream::kBehindBlocks + PcmStream::kAheadBlocks + PcmStream::kHoldBlocks + 16)
        return;
    const size_t lo = pb > PcmStream::kBehindBlocks ? pb - PcmStream::kBehindBlocks : 0;
    size_t hFirst, hLast;
    holdRange(s, hFirst, hLast);
    for (size_t b = 0; b < s.blocks; ++b) {
        if (b >= lo && b < end) {
            b = end - 1;
            continue;
        }
        if (b >= hFirst && b < hLast) continue;
        if (int16_t* p = s.block[b].exchange(nullptr, std::memory_order_seq_cst)) doomed.push_back(p);
    }
    if (doomed.empty()) return;
    waitForReaders();
    for (int16_t* p : doomed) PcmStream::freeBlock(p);
    s.inMemory.fetch_sub(doomed.size(), std::memory_order_relaxed);
    doomed.clear();
}

void decodeLoop(std::weak_ptr<PcmStream> weak, std::unique_ptr<Converter> conv) {
    size_t next = ~size_t(0);
    std::vector<int16_t*> doomed;
    std::vector<float> wave;
    while (!g_stop.load(std::memory_order_relaxed)) {
        std::shared_ptr<PcmStream> s = weak.lock();
        if (!s) break;  // nobody plays this track any more
        constexpr size_t B = PcmStream::kBlockFrames;
        const size_t pb = std::min(s->blocks - 1, s->playPos.load(std::memory_order_relaxed) / B);
        const size_t end = s->windowed ? std::min(s->blocks, pb + PcmStream::kAheadBlocks) : s->blocks;
        // What the mixer needs first: the block being played, then on from there.
        size_t target = ~size_t(0);
        if (!s->get(pb)) target = pb;
        else if (next > pb && next < end && !s->get(next)) target = next;
        else {
            for (size_t b = pb + 1; b < end; ++b)
                if (!s->get(b)) { target = b; break; }
            if (target == ~size_t(0) && !s->windowed)
                for (size_t b = 0; b < pb; ++b)
                    if (!s->get(b)) { target = b; break; }
            if (target == ~size_t(0) && s->windowed) {  // where a loop jumps back to
                size_t hFirst, hLast;
                holdRange(*s, hFirst, hLast);
                for (size_t b = hFirst; b < hLast; ++b)
                    if (!s->get(b)) { target = b; break; }
            }
        }
        if (target == ~size_t(0)) {
            if (!s->windowed) {
                s->finished.store(true);
                break;  // all of it in memory
            }
            s.reset();
            std::this_thread::sleep_for(std::chrono::milliseconds(15));  // window full: wait for the song to move on
            continue;
        }
        if (s->windowed) evictFar(*s, pb, end, doomed);
        const size_t count = s->framesIn(target);
        wave.resize(count * size_t(s->channels));
        conv->decode(uint64_t(target) * B, count, wave.data());
        s->block[target].store(toBlock(wave.data(), wave.size()), std::memory_order_release);
        s->inMemory.fetch_add(1, std::memory_order_relaxed);
        next = target + 1;
    }
    if (auto s = weak.lock()) s->finished.store(true);
    g_live.fetch_sub(1);
}

}  // namespace

// ------------------------------------------------------------------ API --

PcmStream::~PcmStream() {
    if (!block) return;
    for (size_t b = 0; b < blocks; ++b) freeBlock(block[b].load());
}

bool PcmStream::ready(size_t from, size_t to) const {
    to = std::min(to, total);
    if (from >= to) return true;
    for (size_t b = from / kBlockFrames; b <= (to - 1) / kBlockFrames; ++b)
        if (!get(b)) return false;
    return true;
}

std::shared_ptr<Pcm> openAudioStream(const std::string& path, double startFraction, size_t wholeBytes) {
    auto src = openSource(path);
    if (!src) return nullptr;
    auto conv = std::make_unique<Converter>(std::move(src));
    const uint64_t total = conv->total();
    if (total == 0 || total > (uint64_t(1) << 40)) return nullptr;
    auto s = std::make_shared<PcmStream>();
    s->path = path;
    s->channels = conv->channels();
    s->total = size_t(total);
    s->blocks = (s->total + PcmStream::kBlockFrames - 1) / PcmStream::kBlockFrames;
    s->block.reset(new std::atomic<int16_t*>[s->blocks]);
    for (size_t b = 0; b < s->blocks; ++b) s->block[b].store(nullptr);
    s->windowed = uint64_t(total) * uint64_t(s->channels) * 2 > wholeBytes;
    s->playPos.store(size_t(std::clamp(startFraction, 0.0, 1.0) * double(s->total)));
    auto pcm = std::make_shared<Pcm>();
    pcm->channels = s->channels;
    pcm->stream = s;
    pcm->streamFrames = s->total;
    g_live.fetch_add(1);
    std::thread(decodeLoop, std::weak_ptr<PcmStream>(s), std::move(conv)).detach();
    return pcm;
}

bool decodeAudioFile(const std::string& path, Pcm& out, std::string& err, size_t maxBytes) {
    err.clear();
    auto src = openSource(path);
    if (!src) return false;
    Converter conv(std::move(src));
    const uint64_t bytes = conv.total() * uint64_t(conv.channels()) * 2;
    if (bytes > maxBytes) {
        err = "audio too long to load whole (" + std::to_string(bytes >> 20) + " MB): " + path;
        return false;
    }
    out.stream.reset();
    out.streamFrames = 0;
    out.channels = conv.channels();
    const size_t ch = size_t(out.channels), total = size_t(conv.total());
    out.data.resize(total * ch);
    std::vector<float> wave(PcmStream::kBlockFrames * ch);
    for (size_t at = 0; at < total; at += PcmStream::kBlockFrames) {
        const size_t n = std::min(PcmStream::kBlockFrames, total - at);
        conv.decode(at, n, wave.data());
        toInt16(wave.data(), n * ch, out.data.data() + at * ch);
    }
    return true;
}

bool writeWavFile(const std::string& path, const Pcm& p) {
    const uint64_t frames = p.frames(), ch = uint64_t(std::max(1, p.channels));
    const uint64_t bytes = frames * ch * 2;
    if (bytes > 0xFFFFFF00ull) return false;  // WAV sizes are 32-bit
    std::unique_ptr<Converter> conv;
    if (p.stream) {
        auto src = openSource(p.stream->path);
        if (!src) return false;
        conv = std::make_unique<Converter>(std::move(src));
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    w32(uint32_t(36 + bytes));
    std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16);
    w16(1);
    w16(uint16_t(ch));
    w32(uint32_t(kRate));
    w32(uint32_t(kRate * ch * 2));
    w16(uint16_t(ch * 2));
    w16(16);
    std::fwrite("data", 1, 4, f);
    w32(uint32_t(bytes));
    bool ok = true;
    if (conv) {
        std::vector<int16_t> buf(size_t(PcmStream::kBlockFrames * ch));
        std::vector<float> wave(buf.size());
        for (uint64_t at = 0; at < frames && ok; at += PcmStream::kBlockFrames) {
            const size_t n = size_t(std::min<uint64_t>(PcmStream::kBlockFrames, frames - at));
            conv->decode(at, n, wave.data());
            toInt16(wave.data(), n * ch, buf.data());
            ok = std::fwrite(buf.data(), 2, n * ch, f) == n * ch;
        }
    } else {
        ok = std::fwrite(p.data.data(), 2, p.data.size(), f) == p.data.size();
    }
    ok = std::fclose(f) == 0 && ok;
    return ok;
}

void audioReadBegin() { g_readers.fetch_add(1, std::memory_order_seq_cst); }
void audioReadEnd() { g_readers.fetch_add(1, std::memory_order_seq_cst); }

void stopAudioDecoders() {
    g_stop.store(true);
    for (int i = 0; i < 400 && g_live.load() > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

void startAudioDecoders() { g_stop.store(false); }

void setAudioConverter(std::function<std::string(const std::string&)> fn) {
    std::lock_guard<std::mutex> lk(g_convertMtx);
    g_convert = std::move(fn);
}

int liveAudioDecoders() { return g_live.load(); }

}  // namespace gh
