// GHX7BIG1: arbitrary-precision (BigInt) explicit record container.
// Uses big-endian byte-length-prefixed BigInt counts and multi-level Zstandard.
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace ghxbig {

static void check(bool ok) { if (!ok) throw std::runtime_error("invalid GHX7BIG1"); }

static uint32_t u32le(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static std::string readBigIntDecimal(const std::string& buf, size_t& off) {
    check(off + 4 <= buf.size());
    const uint32_t len = u32le(reinterpret_cast<const uint8_t*>(buf.data() + off));
    off += 4;
    check(len > 0 && off + len <= buf.size());
    std::vector<uint32_t> digits(1, 0);  // little-endian base-10 digits
    for (uint32_t i = 0; i < len; ++i) {
        uint32_t carry = uint8_t(buf[off + i]);
        for (size_t k = 0; k < digits.size(); ++k) {
            const uint32_t v = digits[k] * 256u + carry;
            digits[k] = v % 10u;
            carry = v / 10u;
        }
        while (carry > 0) {
            digits.push_back(carry % 10u);
            carry /= 10u;
        }
    }
    off += len;
    std::string out;
    out.reserve(digits.size());
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) out.push_back(char('0' + *it));
    return out;
}

template <class Source>
bool isBigGhx(Source& src) {
    return src.size() >= 8 && src.read(0, 8) == "GHX7BIG1";
}

template <class Source>
std::string readBigGhxTotal(Source& src) {
    check(src.size() >= 12);
    const std::string hdr = src.read(0, std::min<uint64_t>(src.size(), 64));
    check(hdr.compare(0, 8, "GHX7BIG1") == 0);
    size_t off = 8;
    return readBigIntDecimal(hdr, off);
}

}  // namespace ghxbig
