// Charts packed with Zstandard (2.9.1): a .ghx too big even zipped for a
// release file (2 GiB at most) is packed whole with zstd, which takes what
// repeats from far further back than deflate's 32 KB - The System Failure
// Trap's every-note .ghx, 2.5 TB, packs to a few hundred MB. The pack has it
// as <chart>.ghx.zst in zstd's seekable format (contrib/seekable_format):
// independent frames, each with its checksum, then a seek table in a
// skippable frame that says where each frame starts and how much it unpacks
// to. The game reads it where it is, every byte of it, nothing unpacked to
// the disk: the frame that holds what is read is unpacked alone in memory
// (zst::File), the next ones ahead of a reader that goes from one to the
// next. Any zstd unpacks it too (zstd -d), and so does
// godshand --convert <chart>.ghx.zst <chart>.ghx.
#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <streambuf>
#include <string>
#include <vector>

namespace gh::zst {

// The bytes a seekable .zst unpacks to, from its seek table. False (err says
// why) for a file without one: a plain zstd unpacks too, to a size unknown
// until it has.
bool seekableSize(const std::string& path, uint64_t& size, std::string& err);

// Unpacks in (zstd frames one after another; skippable frames, the seek
// table among them, are left out) into out, through out + ".part" renamed
// when it is whole. A seekable file must come to its seek table's size.
// progress(done, total) - total 0 when unknown - is called every 64 MiB and
// stops the unpacking by returning false. False: nothing at out (an earlier
// out stays as it was), err says why.
bool unpack(const std::string& in, const std::string& out, std::string& err,
            const std::function<bool(uint64_t done, uint64_t total)>& progress = {});

// A chart packed so: <name>.ghx.zst (any case), and the name it unpacks to.
bool isPackedChart(const std::string& name);
std::string unpackedName(const std::string& name);

// Packing (2.9.1: a .ghx.zst is one of the formats the game writes): bytes
// into a seekable .zst as stream_zip.py --zst makes it - frames of 64 MiB,
// each with its size and checksum (zstd level 3, 8 MiB back), then the seek
// table - written as out.part and renamed when whole. A GHX's manifest and
// footer, at its end, are a last frame of their own (a song list reads them
// alone). Every build packs (zstd's compressor is in each: CMakeLists.txt,
// GH_GHX_FULL).
class Packer {
public:
    Packer();
    ~Packer();  // not finished: out.part removed
    Packer(const Packer&) = delete;
    Packer& operator=(const Packer&) = delete;
    bool open(const std::string& out, std::string& err);
    bool write(const void* data, size_t n);  // false: error() says why (the disk is full...)
    // The last frame and the seek table, then out.part renamed to out.
    bool finish(std::string& err);
    void abort();  // out.part removed, out left as it was
    const std::string& error() const { return err_; }
    uint64_t bytesIn() const { return in_; }
    uint64_t bytesOut() const { return out_; }

private:
    bool flushFrame();
    size_t ghxManifestAt() const;
    std::string path_, err_;
    FILE* f_ = nullptr;
    void* cctx_ = nullptr;
    std::vector<char> frame_, packed_;
    std::vector<std::pair<uint32_t, uint32_t>> table_;  // each frame: packed, unpacked
    uint64_t in_ = 0, out_ = 0;
};

// A FILE* to write into whose bytes a thread packs (a pipe into a Packer),
// for writers that write a FILE* from start to end (the .ghx of every note
// listed, never whole on the disk: ghx_listed.cpp). The writer fcloses it;
// then finish() waits for the packing (true: out is whole), or abort().
class PackPipe {
public:
    PackPipe();
    ~PackPipe();
    PackPipe(const PackPipe&) = delete;
    PackPipe& operator=(const PackPipe&) = delete;
    FILE* open(const std::string& out, std::string& err);  // nullptr: err says why
    bool finish(std::string& err);
    std::string abort();  // nothing kept; why the packing failed, if it did (else empty)

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

// A file packed whole into out (a .ghx made beside a .ghx.zst, by the
// writers that read their file back to check it). progress(done, total)
// every 64 MiB; false from it stops (err "stopped").
bool packFile(const std::string& in, const std::string& out, std::string& err,
              const std::function<bool(uint64_t done, uint64_t total)>& progress = {});

// A file packed with Zstandard, read where it is: what it unpacks to, any of
// its bytes. In zstd's seekable format any size; a plain .zst (no seek table:
// what any zstd tool writes) up to 256 MB packed, a frame that does not say
// its size unpacked once to learn it. Each frame is unpacked
// alone (its checksum checked) and kept a while, shared by every File open
// on the same file (GHX's reader and its workers among them), a few hundred
// MB at most. Not for two threads at once; one File a thread.
class File {
public:
    File();
    ~File();
    File(File&&) noexcept;
    File& operator=(File&&) noexcept;
    // False (err says why): not there, not Zstandard, damaged, frames too big.
    bool open(const std::string& path, std::string& err);
    bool isOpen() const;
    uint64_t size() const;  // what it unpacks to
    uint64_t frames() const;
    // n bytes at `at` into dst; false (err says why) past the end or for a
    // damaged frame.
    bool read(uint64_t at, void* dst, size_t n, std::string& err);
    // n bytes (64 KiB at most) near the start of a big frame not unpacked
    // yet - a .ghx.zst's header, read before anything else of a frame of
    // 64 MiB: that frame unpacked only as far as they go, nothing kept, its
    // checksum not checked (that is for when it is read). False (nothing
    // done) when it is not so: read() them then. Once a frame, a File.
    bool peekStart(uint64_t at, void* dst, size_t n);
    // What the frame holding `at` has from there to its end, unpacked: valid
    // until the next call on this File.
    bool view(uint64_t at, const char*& data, size_t& len, std::string& err);
    // How its frames are unpacked for this File: knownRight, a file checked
    // before and the same bytes since (its frames' checksums not computed
    // again); findRepeats, each frame's repeated bytes found as it is
    // unpacked, for repeatEnd.
    void readAs(bool knownRight, bool findRepeats);
    // From `at` (in the frame view() gave last) on, how far each byte is the
    // same as the one `period` before it: end, and true when a whole period
    // at least is (the blocks of a long run of one record, ghx_listed.cpp).
    bool repeatEnd(uint64_t at, uint32_t period, uint64_t& end);

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

// While one lives, the streambufs this thread opens (openStreambuf) are for
// a look at a file (GHX's Reader::summary for a song list): their frames
// unpacked without their checksums, what is read there checked by a hash of
// its own (a GHX manifest's SHA-256).
class Glance {
public:
    Glance();
    ~Glance();
    Glance(const Glance&) = delete;
    Glance& operator=(const Glance&) = delete;
};

// A std::streambuf over a File, for GHX's reader (ghx::set_source_opener):
// reads and seeks, the get area the unpacked frame itself. A damaged frame
// throws std::runtime_error from underflow (GHX's reader passes it on).
// Throws std::runtime_error (why) when it cannot open path.
std::unique_ptr<std::streambuf> openStreambuf(const std::string& path);

// A chart's bytes read in order (seeks too) from the file as it is or, for a
// .zst, packed: what the reader of long runs (ghx_listed.cpp) goes through.
class ChartBytes {
public:
    ChartBytes() = default;
    ~ChartBytes();
    ChartBytes(const ChartBytes&) = delete;
    ChartBytes& operator=(const ChartBytes&) = delete;
    bool open(const std::string& path, std::string& err);
    bool seek(uint64_t at);
    // All n bytes, or false (err() says why: cut short, damaged).
    bool read(void* dst, size_t n);
    // The next n bytes where they are, not copied (issue #228: a chart's
    // blocks compared as they are unpacked): true with data on them, valid
    // until the next call, and the position past them; false when they are
    // not in one piece there (a plain file's, or across two frames), nothing
    // moved - read() them then.
    bool next(size_t n, const char*& data);
    // The same, the position left where it is.
    bool peek(size_t n, const char*& data);
    bool packed() const { return packed_; }  // a .ghx.zst, read frame by frame
    // A .ghx.zst's File::readAs, and its File::repeatEnd at the position.
    void readAs(bool knownRight, bool findRepeats) {
        if (packed_) z_.readAs(knownRight, findRepeats);
    }
    bool repeatEnd(uint32_t period, uint64_t& end) { return packed_ && z_.repeatEnd(pos_, period, end); }
    const std::string& err() const { return err_; }

private:
    FILE* f_ = nullptr;
    std::vector<char> buf_;
    File z_;
    bool packed_ = false;
    uint64_t pos_ = 0;
    uint64_t base_ = 0, end_ = UINT64_MAX;  // a chart stored in a mod's zip: where it is in it, its size
    std::string err_;
};

}  // namespace gh::zst
