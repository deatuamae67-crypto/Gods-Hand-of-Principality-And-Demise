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

// A file packed with Zstandard, read where it is: what it unpacks to, any of
// its bytes. In zstd's seekable format any size; a plain .zst (frames that
// say their size, no seek table) up to 256 MB packed. Each frame is unpacked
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
    // What the frame holding `at` has from there to its end, unpacked: valid
    // until the next call on this File.
    bool view(uint64_t at, const char*& data, size_t& len, std::string& err);

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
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
    const std::string& err() const { return err_; }

private:
    FILE* f_ = nullptr;
    std::vector<char> buf_;
    File z_;
    bool packed_ = false;
    uint64_t pos_ = 0;
    std::string err_;
};

}  // namespace gh::zst
