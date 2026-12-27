// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "system_media.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "vfs.hpp"

#if defined(__ANDROID__)
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <sys/stat.h>
#include <unistd.h>
#define GH_SYSMEDIA_ANDROID 1
#elif defined(_WIN32) && !defined(GH_WINDOWS_LEGACY)
// Media Foundation's source reader (Windows 7 and later): its functions are
// looked up at run time, so Windows editions without the media features
// (N and KN) still start, and its GUIDs are defined here (no import library).
#ifndef NOMINMAX
#define NOMINMAX  // std::min and std::max, not windows.h's min and max macros (MSVC)
#endif
#include <windows.h>
#include <initguid.h>  // (after windows.h: only the media headers' GUIDs are defined here)
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <mutex>
#define GH_SYSMEDIA_WINDOWS 1
#endif

namespace gh::sysmedia {

namespace {

// YUV 4:2:0 (studio range, BT.601) to RGBA, `step` pixels apart (2: half
// size). uvStep 1 for planar chroma, 2 for interleaved.
inline uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }
[[maybe_unused]] void yuvToRgba(const uint8_t* y0, int yStride, const uint8_t* u0, const uint8_t* v0, int uvStride, int uvStep,
                                int w, int h, int step, uint8_t* out) {
    const int ow = w / step, oh = h / step;
    for (int oy = 0; oy < oh; ++oy) {
        const int sy = oy * step;
        const uint8_t* yr = y0 + size_t(sy) * size_t(yStride);
        const uint8_t* ur = u0 + size_t(sy / 2) * size_t(uvStride);
        const uint8_t* vr = v0 + size_t(sy / 2) * size_t(uvStride);
        uint8_t* o = out + size_t(oy) * size_t(ow) * 4;
        for (int ox = 0; ox < ow; ++ox, o += 4) {
            const int sx = ox * step;
            const int Y = 298 * (int(yr[sx]) - 16) + 128;
            const int U = int(ur[(sx / 2) * uvStep]) - 128, V = int(vr[(sx / 2) * uvStep]) - 128;
            o[0] = clamp8((Y + 409 * V) >> 8);
            o[1] = clamp8((Y - 100 * U - 208 * V) >> 8);
            o[2] = clamp8((Y + 516 * U) >> 8);
            o[3] = 255;
        }
    }
}

}  // namespace

// ================================================================ Android ==
#if GH_SYSMEDIA_ANDROID

namespace {

// A file's track of one kind ("audio/" or "video/") and its decoder.
struct Track {
    int fd = -1;
    AMediaExtractor* ex = nullptr;
    AMediaCodec* codec = nullptr;
    AMediaFormat* fmt = nullptr;  // the track's
    bool inputDone = false, outputDone = false;
    int64_t durationUs = 0;

    ~Track() {
        if (codec) {
            AMediaCodec_stop(codec);
            AMediaCodec_delete(codec);
        }
        if (fmt) AMediaFormat_delete(fmt);
        if (ex) AMediaExtractor_delete(ex);
        if (fd >= 0) ::close(fd);
    }

    bool open(const std::string& path, const char* kind, bool video) {
        // A mod's file inside its zip: where it lies when stored, else its copy.
        std::string file = path;
        int64_t off = 0, len = -1;
        if (vfs::inZip(path)) {
            vfs::Slice sl;
            if (vfs::slice(path, sl)) {
                file = sl.file;
                off = int64_t(sl.offset);
                len = int64_t(sl.size);
            } else {
                file = vfs::localPath(path);
                if (file.empty()) return false;
            }
        }
        fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        if (len < 0) {
            struct stat st {};
            if (fstat(fd, &st) != 0) return false;
            len = int64_t(st.st_size);
        }
        ex = AMediaExtractor_new();
        if (!ex || AMediaExtractor_setDataSourceFd(ex, fd, off, len) != AMEDIA_OK) return false;
        const size_t kindLen = std::strlen(kind);
        std::string mime;
        const size_t n = AMediaExtractor_getTrackCount(ex);
        for (size_t i = 0; i < n && !fmt; ++i) {
            AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, i);
            if (!f) continue;
            const char* m = nullptr;
            if (AMediaFormat_getString(f, "mime", &m) && m && std::strncmp(m, kind, kindLen) == 0 &&
                AMediaExtractor_selectTrack(ex, i) == AMEDIA_OK) {
                mime = m;  // (the text belongs to the format)
                fmt = f;
            } else {
                AMediaFormat_delete(f);
            }
        }
        if (!fmt) return false;
        AMediaFormat_getInt64(fmt, "durationUs", &durationUs);
        codec = AMediaCodec_createDecoderByType(mime.c_str());
        if (!codec) return false;
        if (video) AMediaFormat_setInt32(fmt, "color-format", 0x7F420888);  // COLOR_FormatYUV420Flexible
        if (AMediaCodec_configure(codec, fmt, nullptr, nullptr, 0) != AMEDIA_OK || AMediaCodec_start(codec) != AMEDIA_OK) {
            AMediaCodec_delete(codec);
            codec = nullptr;
            return false;
        }
        return true;
    }

    // Gives the decoder the file's next samples, as many as it takes now.
    void feed() {
        while (!inputDone) {
            const ssize_t i = AMediaCodec_dequeueInputBuffer(codec, 0);
            if (i < 0) return;
            size_t cap = 0;
            uint8_t* buf = AMediaCodec_getInputBuffer(codec, size_t(i), &cap);
            const ssize_t n = buf ? AMediaExtractor_readSampleData(ex, buf, cap) : -1;
            if (n < 0) {
                AMediaCodec_queueInputBuffer(codec, size_t(i), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                inputDone = true;
                return;
            }
            const int64_t t = AMediaExtractor_getSampleTime(ex);
            AMediaCodec_queueInputBuffer(codec, size_t(i), 0, size_t(n), uint64_t(std::max<int64_t>(0, t)), 0);
            AMediaExtractor_advance(ex);
        }
    }

    void seekUs(int64_t us) {
        AMediaExtractor_seekTo(ex, std::max<int64_t>(0, us), AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
        AMediaCodec_flush(codec);
        inputDone = outputDone = false;
    }
};

class AndroidAudio final : public AudioReader {
public:
    bool open(const std::string& path) {
        if (!t_.open(path, "audio/", false)) return false;
        int32_t r = 0, c = 0;
        AMediaFormat_getInt32(t_.fmt, "sample-rate", &r);
        AMediaFormat_getInt32(t_.fmt, "channel-count", &c);
        outRate_ = r > 0 ? r : 0;
        outCh_ = c > 0 ? c : 0;
        // The first sound decoded now: the decoder's own rate and channels
        // (HE-AAC doubles the file's rate) are known from here on.
        if (!fill()) return false;
        rate = unsigned(outRate_);
        channels = unsigned(outCh_);
        frames = t_.durationUs > 0 ? uint64_t((t_.durationUs * int64_t(rate) + 500000) / 1000000) : 0;
        return rate > 0 && channels > 0 && frames > 0;
    }

    size_t read(float* out, size_t n) override {
        size_t got = 0;
        while (got < n) {
            if (at_ >= pend_.size() && !fill()) break;
            const size_t k = std::min((pend_.size() - at_) / channels, n - got);
            std::memcpy(out + got * channels, pend_.data() + at_, k * channels * sizeof(float));
            at_ += k * channels;
            got += k;
        }
        return got;
    }

    bool seek(uint64_t frame) override {
        const int64_t us = int64_t(frame * 1000000 / std::max(1u, rate));
        t_.seekUs(us);
        pend_.clear();
        at_ = 0;
        skipTo_ = int64_t(frame);  // what the key point before it decodes first is dropped
        return true;
    }

private:
    void readFormat() {
        AMediaFormat* f = AMediaCodec_getOutputFormat(t_.codec);
        if (!f) return;
        int32_t v = 0;
        if (AMediaFormat_getInt32(f, "sample-rate", &v) && v > 0 && rate == 0) outRate_ = v;
        if (AMediaFormat_getInt32(f, "channel-count", &v) && v > 0) decCh_ = v;
        enc_ = AMediaFormat_getInt32(f, "pcm-encoding", &v) ? v : 2;  // 2: 16-bit, 4: float
        AMediaFormat_delete(f);
    }

    // The next decoded buffer into pend_ (as `channels` channels); false at the end.
    bool fill() {
        pend_.clear();
        at_ = 0;
        for (int k = 0; k < 4000; ++k) {
            if (t_.outputDone) return false;
            t_.feed();
            AMediaCodecBufferInfo info{};
            const ssize_t o = AMediaCodec_dequeueOutputBuffer(t_.codec, &info, 2000);
            if (o == AMEDIACODEC_INFO_TRY_AGAIN_LATER || o == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                readFormat();
                continue;
            }
            if (o < 0) return false;
            if (decCh_ == 0) readFormat();
            size_t cap = 0;
            uint8_t* d = AMediaCodec_getOutputBuffer(t_.codec, size_t(o), &cap);
            const bool end = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
            if (d && info.size > 0 && size_t(info.offset) + size_t(info.size) <= cap)
                append(d + info.offset, size_t(info.size), info.presentationTimeUs);
            AMediaCodec_releaseOutputBuffer(t_.codec, size_t(o), false);
            if (end) t_.outputDone = true;
            if (!pend_.empty()) return true;
        }
        return false;
    }

    void append(const uint8_t* d, size_t bytes, int64_t ptsUs) {
        const int dc = decCh_ > 0 ? decCh_ : outCh_;
        if (dc <= 0) return;
        if (outCh_ <= 0) outCh_ = dc;
        const size_t bps = enc_ == 4 ? 4 : 2;
        size_t n = bytes / (bps * size_t(dc));
        size_t first = 0;
        if (skipTo_ >= 0 && outRate_ > 0) {  // after a seek: from the frame asked for
            const int64_t at = ptsUs * int64_t(outRate_) / 1000000;
            if (at + int64_t(n) <= skipTo_) return;
            if (at < skipTo_) first = size_t(skipTo_ - at);
            skipTo_ = -1;
        }
        const int oc = outCh_;
        pend_.resize((n - first) * size_t(oc));
        float* o = pend_.data();
        for (size_t f = first; f < n; ++f)
            for (int c = 0; c < oc; ++c) {
                const size_t i = f * size_t(dc) + size_t(std::min(c, dc - 1));
                float s;
                if (bps == 4) std::memcpy(&s, d + i * 4, 4);
                else {
                    int16_t v;
                    std::memcpy(&v, d + i * 2, 2);
                    s = float(v) / 32768.0f;
                }
                *o++ = s;
            }
    }

    Track t_;
    std::vector<float> pend_;
    size_t at_ = 0;
    int outRate_ = 0, outCh_ = 0, decCh_ = 0, enc_ = 2;
    int64_t skipTo_ = -1;
};

class AndroidVideo final : public VideoReader {
public:
    bool open(const std::string& path) {
        if (!t_.open(path, "video/", true)) return false;
        AMediaFormat_getInt32(t_.fmt, "width", &fw_);
        AMediaFormat_getInt32(t_.fmt, "height", &fh_);
        duration = double(t_.durationUs) / 1e6;
        // The first frame now: the decoder's true size and layout.
        if (!decode(first_, firstT_)) return false;
        haveFirst_ = true;
        return width > 0 && height > 0;
    }

    bool next(std::vector<uint8_t>& rgba, double& t) override {
        if (haveFirst_) {
            haveFirst_ = false;
            rgba.swap(first_);
            t = firstT_;
            return true;
        }
        return decode(rgba, t);
    }

    bool seek(double s) override {
        haveFirst_ = false;
        t_.seekUs(int64_t(s * 1e6));
        return true;
    }

private:
    void readFormat() {
        AMediaFormat* f = AMediaCodec_getOutputFormat(t_.codec);
        if (!f) return;
        int32_t v = 0;
        if (AMediaFormat_getInt32(f, "color-format", &v) && v != color_) {
            color_ = v;
            layout_ = 0;  // planar or interleaved chroma: known again from the next picture
        }
        if (AMediaFormat_getInt32(f, "width", &v) && v > 0) fw_ = v;
        if (AMediaFormat_getInt32(f, "height", &v) && v > 0) fh_ = v;
        stride_ = AMediaFormat_getInt32(f, "stride", &v) && v >= fw_ ? v : fw_;
        slice_ = AMediaFormat_getInt32(f, "slice-height", &v) && v >= fh_ ? v : fh_;
        cl_ = AMediaFormat_getInt32(f, "crop-left", &v) ? v : 0;
        ct_ = AMediaFormat_getInt32(f, "crop-top", &v) ? v : 0;
        cr_ = AMediaFormat_getInt32(f, "crop-right", &v) ? v : fw_ - 1;
        cb_ = AMediaFormat_getInt32(f, "crop-bottom", &v) ? v : fh_ - 1;
        AMediaFormat_delete(f);
        known_ = true;
    }

    bool decode(std::vector<uint8_t>& rgba, double& t) {
        for (int k = 0; k < 3000; ++k) {
            if (t_.outputDone) return false;
            t_.feed();
            AMediaCodecBufferInfo info{};
            const ssize_t o = AMediaCodec_dequeueOutputBuffer(t_.codec, &info, 3000);
            if (o == AMEDIACODEC_INFO_TRY_AGAIN_LATER || o == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                readFormat();
                continue;
            }
            if (o < 0) return false;
            if (!known_) readFormat();
            size_t cap = 0;
            uint8_t* d = AMediaCodec_getOutputBuffer(t_.codec, size_t(o), &cap);
            const bool end = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
            bool got = false;
            if (d && info.size > 0 && size_t(info.offset) + size_t(info.size) <= cap)
                got = convert(d + info.offset, size_t(info.size), rgba);
            t = double(info.presentationTimeUs) / 1e6;
            AMediaCodec_releaseOutputBuffer(t_.codec, size_t(o), false);
            if (end) t_.outputDone = true;
            if (got) return true;
        }
        return false;
    }

    // Planar chroma (I420) or interleaved (NV12)? Said by the usual colour
    // formats; for the "flexible" one (the decoder's choice) seen in the
    // picture: interleaved U and V differ from byte to byte more than from
    // one byte to the one after next, planar chroma the other way round.
    bool planarChroma(const uint8_t* c, size_t bytes) {
        if (color_ == 19 || color_ == 20) return true;   // COLOR_FormatYUV420Planar / PackedPlanar
        if (color_ == 21 || color_ == 39 || (color_ & 0xFFFFFF00) == 0x7FA30C00) return false;  // SemiPlanar (+ vendors')
        if (layout_ == 0) {
            uint64_t d1 = 0, d2 = 0;
            const size_t n = std::min<size_t>(bytes, size_t(1) << 16);
            for (size_t i = 2; i < n; ++i) {
                d1 += uint64_t(std::abs(int(c[i]) - int(c[i - 1])));
                d2 += uint64_t(std::abs(int(c[i]) - int(c[i - 2])));
            }
            // A picture with no colour to tell by (grey, black) leaves it for
            // the next one; either reading gives the same picture then.
            if (d1 + d2 < n) return false;
            layout_ = d2 < d1 ? 2 : 1;  // 2: interleaved
        }
        return layout_ == 1;
    }

    // One decoded picture (I420, or NV12 for the semi-planar layouts) as RGBA.
    bool convert(const uint8_t* d, size_t n, std::vector<uint8_t>& rgba) {
        const int cw = cr_ - cl_ + 1, ch = cb_ - ct_ + 1;
        if (cw <= 0 || ch <= 0 || cl_ < 0 || ct_ < 0) return false;
        const size_t ySize = size_t(stride_) * size_t(slice_);
        if (n <= ySize) return false;
        const bool planar = planarChroma(d + ySize, n - ySize);
        const size_t need = ySize + (planar ? 2 * size_t(stride_ / 2) * size_t((slice_ + 1) / 2) : size_t(stride_) * size_t((slice_ + 1) / 2));
        if (n < need - size_t(stride_)) return false;  // (the last chroma row's padding may be left out)
        const int step = cw > 1280 ? 2 : 1;  // big videos at half size: the background is scaled anyway
        width = cw / step;
        height = ch / step;
        rgba.resize(size_t(width) * size_t(height) * 4);
        const uint8_t* y0 = d + size_t(ct_) * size_t(stride_) + size_t(cl_);
        if (planar) {
            const int cs = stride_ / 2;
            const uint8_t* u = d + ySize + size_t(ct_ / 2) * size_t(cs) + size_t(cl_ / 2);
            const uint8_t* v = d + ySize + size_t(cs) * size_t((slice_ + 1) / 2) + size_t(ct_ / 2) * size_t(cs) + size_t(cl_ / 2);
            yuvToRgba(y0, stride_, u, v, cs, 1, cw, ch, step, rgba.data());
        } else {
            const uint8_t* uv = d + ySize + size_t(ct_ / 2) * size_t(stride_) + size_t(cl_ / 2) * 2;
            yuvToRgba(y0, stride_, uv, uv + 1, stride_, 2, cw, ch, step, rgba.data());
        }
        return true;
    }

    Track t_;
    int32_t fw_ = 0, fh_ = 0;
    int color_ = 21, stride_ = 0, slice_ = 0, cl_ = 0, ct_ = 0, cr_ = -1, cb_ = -1;
    int layout_ = 0;  // for the flexible format: 0 not known yet, 1 planar, 2 interleaved
    bool known_ = false;
    std::vector<uint8_t> first_;
    double firstT_ = 0;
    bool haveFirst_ = false;
};

}  // namespace

bool available() { return true; }

std::unique_ptr<AudioReader> openAudio(const std::string& path) {
    auto r = std::make_unique<AndroidAudio>();
    if (!r->open(path)) return nullptr;
    return r;
}

std::unique_ptr<VideoReader> openVideo(const std::string& path) {
    auto r = std::make_unique<AndroidVideo>();
    if (!r->open(path)) return nullptr;
    return r;
}

// ================================================================ Windows ==
#elif GH_SYSMEDIA_WINDOWS

namespace {

typedef HRESULT(WINAPI* StartupFn)(ULONG, DWORD);
typedef HRESULT(WINAPI* CreateAttributesFn)(IMFAttributes**, UINT32);
typedef HRESULT(WINAPI* CreateMediaTypeFn)(IMFMediaType**);
typedef HRESULT(WINAPI* CreateReaderFn)(LPCWSTR, IMFAttributes*, IMFSourceReader**);

struct Mf {
    CreateAttributesFn createAttributes = nullptr;
    CreateMediaTypeFn createMediaType = nullptr;
    CreateReaderFn createReader = nullptr;
    bool ok = false;
};

// Media Foundation, started once (MF_VERSION of Windows 7's SDK).
const Mf& mf() {
    static Mf m;
    static std::once_flag once;
    std::call_once(once, [] {
        HMODULE plat = LoadLibraryW(L"mfplat.dll");
        HMODULE rw = LoadLibraryW(L"mfreadwrite.dll");
        if (!plat || !rw) return;
        auto startup = reinterpret_cast<StartupFn>(reinterpret_cast<void*>(GetProcAddress(plat, "MFStartup")));
        m.createAttributes = reinterpret_cast<CreateAttributesFn>(reinterpret_cast<void*>(GetProcAddress(plat, "MFCreateAttributes")));
        m.createMediaType = reinterpret_cast<CreateMediaTypeFn>(reinterpret_cast<void*>(GetProcAddress(plat, "MFCreateMediaType")));
        m.createReader = reinterpret_cast<CreateReaderFn>(reinterpret_cast<void*>(GetProcAddress(rw, "MFCreateSourceReaderFromURL")));
        if (!startup || !m.createAttributes || !m.createMediaType || !m.createReader) return;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m.ok = SUCCEEDED(startup(0x00020070, 0));  // MFSTARTUP_FULL
    });
    return m;
}

// COM on the thread that calls (each thread once; another model already
// there is kept: Media Foundation's objects work from either).
void comHere() {
    thread_local bool done = false;
    if (!done) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        done = true;
    }
}

template <class T> void release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(std::max(0, n)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), n);
    return w;
}

// A reader of one stream of the file (`video`: its first picture stream,
// else its first sound stream), giving `subtype` (float sound, RGB32 pictures).
IMFSourceReader* openReader(const std::string& pathIn, bool video, const GUID& subtype) {
    const Mf& m = mf();
    if (!m.ok) return nullptr;
    comHere();
    const std::string path = vfs::inZip(pathIn) ? vfs::localPath(pathIn) : pathIn;  // Media Foundation opens files by name
    if (path.empty()) return nullptr;
    IMFAttributes* attr = nullptr;
    if (FAILED(m.createAttributes(&attr, 2))) return nullptr;
    if (video) attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);  // YUV to RGB32 on the way out
    IMFSourceReader* r = nullptr;
    const HRESULT hr = m.createReader(wide(path).c_str(), attr, &r);
    release(attr);
    if (FAILED(hr) || !r) return nullptr;
    const DWORD stream = video ? DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM) : DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    IMFMediaType* t = nullptr;
    bool ok = SUCCEEDED(r->SetStreamSelection(stream, TRUE)) && SUCCEEDED(m.createMediaType(&t));
    ok = ok && SUCCEEDED(t->SetGUID(MF_MT_MAJOR_TYPE, video ? MFMediaType_Video : MFMediaType_Audio));
    ok = ok && SUCCEEDED(t->SetGUID(MF_MT_SUBTYPE, subtype));
    ok = ok && SUCCEEDED(r->SetCurrentMediaType(stream, nullptr, t));
    release(t);
    if (!ok) release(r);
    return r;
}

double durationOf(IMFSourceReader* r) {
    PROPVARIANT v;
    PropVariantInit(&v);
    double s = 0;
    if (SUCCEEDED(r->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &v)) && v.vt == VT_UI8)
        s = double(v.uhVal.QuadPart) / 1e7;
    PropVariantClear(&v);
    return s;
}

bool seekReader(IMFSourceReader* r, double seconds) {
    PROPVARIANT v;
    PropVariantInit(&v);
    v.vt = VT_I8;
    v.hVal.QuadPart = LONGLONG(std::max(0.0, seconds) * 1e7);
    // The time format: GUID_NULL (100-nanosecond units), as a GUID of zeros
    // of its own - nothing to take from uuid.lib.
    static const GUID kHundredNs{};
    const HRESULT hr = r->SetCurrentPosition(kHundredNs, v);
    PropVariantClear(&v);
    return SUCCEEDED(hr);
}

// IMF2DBuffer's interface ID, a constant of its own: the Windows SDK's
// mfobjects.h only declares IID_IMF2DBuffer (it is defined in mfuuid.lib,
// which is not linked), where MinGW's headers define it here.
const IID kIidMf2DBuffer = {0x7dc9d5f9, 0x9ed9, 0x44ec, {0x9b, 0xbf, 0x06, 0x00, 0xbb, 0x58, 0x9f, 0xbb}};

class WinAudio final : public AudioReader {
public:
    ~WinAudio() override { release(r_); }

    bool open(const std::string& path) {
        r_ = openReader(path, false, MFAudioFormat_Float);
        if (!r_) return false;
        IMFMediaType* t = nullptr;
        if (FAILED(r_->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &t))) return false;
        UINT32 ch = 0, hz = 0;
        t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
        t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &hz);
        release(t);
        rate = hz;
        channels = ch;
        frames = uint64_t(durationOf(r_) * double(rate) + 0.5);
        return rate > 0 && channels > 0 && frames > 0;
    }

    size_t read(float* out, size_t n) override {
        comHere();
        size_t got = 0;
        while (got < n) {
            if (at_ >= pend_.size() && !fill()) break;
            const size_t k = std::min((pend_.size() - at_) / channels, n - got);
            std::memcpy(out + got * channels, pend_.data() + at_, k * channels * sizeof(float));
            at_ += k * channels;
            got += k;
        }
        return got;
    }

    bool seek(uint64_t frame) override {
        comHere();
        pend_.clear();
        at_ = 0;
        ended_ = false;
        skipTo_ = int64_t(frame);
        return seekReader(r_, double(frame) / double(std::max(1u, rate)));
    }

private:
    bool fill() {
        pend_.clear();
        at_ = 0;
        for (int k = 0; k < 1000 && !ended_; ++k) {
            DWORD idx = 0, flags = 0;
            LONGLONG ts = 0;
            IMFSample* s = nullptr;
            if (FAILED(r_->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &idx, &flags, &ts, &s))) {
                ended_ = true;
                break;
            }
            if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) ended_ = true;
            if (!s) continue;
            IMFMediaBuffer* b = nullptr;
            if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
                BYTE* p = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
                    const size_t n = size_t(len) / (sizeof(float) * channels);
                    size_t first = 0;
                    if (skipTo_ >= 0) {  // after a seek: from the frame asked for
                        const int64_t at = int64_t(double(ts) * double(rate) / 1e7 + 0.5);
                        if (at + int64_t(n) <= skipTo_) first = n;
                        else {
                            if (at < skipTo_) first = size_t(skipTo_ - at);
                            skipTo_ = -1;
                        }
                    }
                    if (first < n) {
                        const float* f = reinterpret_cast<const float*>(p);
                        pend_.assign(f + first * channels, f + n * channels);
                    }
                    b->Unlock();
                }
                release(b);
            }
            release(s);
            if (!pend_.empty()) return true;
        }
        return false;
    }

    IMFSourceReader* r_ = nullptr;
    std::vector<float> pend_;
    size_t at_ = 0;
    int64_t skipTo_ = -1;
    bool ended_ = false;
};

class WinVideo final : public VideoReader {
public:
    ~WinVideo() override { release(r_); }

    bool open(const std::string& path) {
        r_ = openReader(path, true, MFVideoFormat_RGB32);
        if (!r_) return false;
        if (!readType()) return false;
        duration = durationOf(r_);
        return width > 0 && height > 0;
    }

    bool next(std::vector<uint8_t>& rgba, double& t) override {
        comHere();
        for (int k = 0; k < 1000; ++k) {
            DWORD idx = 0, flags = 0;
            LONGLONG ts = 0;
            IMFSample* s = nullptr;
            if (FAILED(r_->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &idx, &flags, &ts, &s))) return false;
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) readType();
            const bool end = (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) != 0;
            if (!s) {
                if (end) return false;
                continue;
            }
            const bool got = copy(s, rgba);
            release(s);
            t = double(ts) / 1e7;
            if (got) return true;
            if (end) return false;
        }
        return false;
    }

    bool seek(double s) override {
        comHere();
        return seekReader(r_, s);
    }

private:
    bool readType() {
        IMFMediaType* t = nullptr;
        if (FAILED(r_->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &t))) return false;
        UINT64 size = 0;
        t->GetUINT64(MF_MT_FRAME_SIZE, &size);
        fw_ = int(UINT32(size >> 32));
        fh_ = int(UINT32(size & 0xFFFFFFFFu));
        UINT32 st = 0;
        stride_ = SUCCEEDED(t->GetUINT32(MF_MT_DEFAULT_STRIDE, &st)) ? int(INT32(st)) : fw_ * 4;
        // The picture inside the coded frame (a 1080p H.264 frame is 1088 high).
        MFVideoArea area{};
        UINT32 got = 0;
        ox_ = oy_ = 0;
        width = fw_;
        height = fh_;
        if (SUCCEEDED(t->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area, &got)) &&
            got == sizeof area && area.Area.cx > 0 && area.Area.cy > 0 && area.OffsetX.value >= 0 && area.OffsetY.value >= 0 &&
            area.OffsetX.value + area.Area.cx <= fw_ && area.OffsetY.value + area.Area.cy <= fh_) {
            ox_ = area.OffsetX.value;
            oy_ = area.OffsetY.value;
            width = int(area.Area.cx);
            height = int(area.Area.cy);
        }
        release(t);
        return fw_ > 0 && fh_ > 0;
    }

    // BGRX rows (scanline 0 and the pitch from the buffer when it says them) to RGBA.
    bool copy(IMFSample* s, std::vector<uint8_t>& rgba) {
        IMFMediaBuffer* b = nullptr;
        if (FAILED(s->ConvertToContiguousBuffer(&b))) return false;
        bool ok = false;
        IMF2DBuffer* b2 = nullptr;
        BYTE* row0 = nullptr;
        LONG pitch = 0;
        BYTE* p = nullptr;
        DWORD len = 0;
        bool locked2d = false, locked = false;
        if (SUCCEEDED(b->QueryInterface(kIidMf2DBuffer, reinterpret_cast<void**>(&b2))) && SUCCEEDED(b2->Lock2D(&row0, &pitch))) {
            locked2d = true;
        } else if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
            locked = true;
            pitch = stride_;
            row0 = pitch < 0 ? p + size_t(-pitch) * size_t(fh_ - 1) : p;
            if (size_t(std::abs(pitch)) * size_t(fh_) > size_t(len)) row0 = nullptr;
        }
        if (row0 && std::abs(pitch) >= fw_ * 4) {
            rgba.resize(size_t(width) * size_t(height) * 4);
            for (int y = 0; y < height; ++y) {
                const BYTE* src = row0 + ptrdiff_t(oy_ + y) * ptrdiff_t(pitch) + ptrdiff_t(ox_) * 4;
                uint8_t* o = rgba.data() + size_t(y) * size_t(width) * 4;
                for (int x = 0; x < width; ++x, src += 4, o += 4) {
                    o[0] = src[2];
                    o[1] = src[1];
                    o[2] = src[0];
                    o[3] = 255;
                }
            }
            ok = true;
        }
        if (locked2d) b2->Unlock2D();
        if (locked) b->Unlock();
        release(b2);
        release(b);
        return ok;
    }

    IMFSourceReader* r_ = nullptr;
    int fw_ = 0, fh_ = 0, stride_ = 0, ox_ = 0, oy_ = 0;
};

}  // namespace

bool available() { return mf().ok; }

std::unique_ptr<AudioReader> openAudio(const std::string& path) {
    auto r = std::make_unique<WinAudio>();
    if (!r->open(path)) return nullptr;
    return r;
}

std::unique_ptr<VideoReader> openVideo(const std::string& path) {
    auto r = std::make_unique<WinVideo>();
    if (!r->open(path)) return nullptr;
    return r;
}

// ============================================================ the others ==
#else

bool available() { return false; }
std::unique_ptr<AudioReader> openAudio(const std::string&) { return nullptr; }
std::unique_ptr<VideoReader> openVideo(const std::string&) { return nullptr; }

#endif

}  // namespace gh::sysmedia
